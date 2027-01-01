# C++ quick start

[Download csv.hpp](csv.hpp) ·
[Install with CMake or use C++ modules](https://github.com/vincentlaucsb/csv-parser#cmake-instructions) ·
[JavaScript (Quail CSV)](javascript/index.html) ·
[JavaScript playground](javascript/playground.html) ·
[CSV trace explorer](trace.html) ·
[CSV viewer and editor](web-viewer/) ·
[Python (fastpycsv)](python/index.html)

## Read a CSV with iterators

Include `"csv.hpp"` and open your file with `csv::CSVReader reader("trades.csv");`.
Here's how to add up the value of all the trades.

\snippet{trimleft} tests/bound_reads/test_bound_reads.cpp Iterator trade total

A range-based `for` streams one csv::CSVRow at a time, even if the file
is bigger than RAM. The iterator is single-pass. Copy a row to keep it
after you advance. You can [iterate over its fields](@ref row_iterators)
too, or use csv::CSVRow::to_json() and csv::CSVRow::to_json_array().

By default, the reader guesses the delimiter and header and skips rows
with a different field count. No header? Pass `csv::CSVFormat().no_header()`
to keep the first row, then access fields by position, starting at `row[0]`.

## Choose where the rows go

| What are you doing? | Try this |
| --- | --- |
| Looking through a file | Loop over the reader or call csv::CSVReader::read_row() for one row at a time. |
| Inspecting fields in a callback | Use csv::CSVReader::for_each_row() with a [borrowed CSVRowView](@ref row_callbacks). Copy any text you need before returning. Check the returned `CSVError`. |
| Summing a couple of columns | [Bind local variables](@ref bound_column_reads) with `reader.bind_columns()`. |
| Passing records to another function | Iterate over `reader.rows<Trade>()` or reuse a `Trade` with `reader.read_row(trade)`. [Map columns to members](@ref customizing_reflection) with C++11 traits or C++26 reflection. |
| Processing a batch at a time | Fill a vector with `reader.read_chunk(rows, 4096)`. [Edit the batch or process columns in parallel](@ref high_performance_etl). |
| Keeping everything | [Construct a vector](@ref collect_rows) or load a [DataFrame](@ref dataframe_keys) for editing and keyed lookup. |

All these operations share a cursor. Use csv::CSVReader::has_next_row()
or csv::CSVReader::try_has_next_row() to peek without consuming a row.
[Choosing a read API and tuning the parser](@ref csv_tuning) compares
the options on numbers, string views and owning strings.

### Collect the remaining rows {#collect_rows}

Want to go back and forth? With `<vector>` and an open reader, you can
save every remaining row in order.

\snippet{trimleft} tests/bound_reads/test_typed_reads.cpp CSVRow vector construction

Or, with a [mapped record type](@ref typed_record_reads), keep just the
members you need.

\snippet{trimleft} tests/bound_reads/test_typed_reads.cpp Typed vector construction

Pick one of these examples per reader. Both drain it, and both vectors
survive it. Use `std::string` for mapped text. Direct vector construction
requires exceptions. For [checked reads](@ref no_exceptions), open the
reader with `try_open()` and use `try_read_row()` or `try_read_chunk()`.

## Read typed fields

Use `field.get<T>()` when the field must convert. If a blank or malformed
field is business as usual, `field.try_get(out)` lets you handle it in the
loop. The [scalar conversion reference](@ref scalar_conversions) covers
numbers, booleans, timestamps, `std::optional` (C++17) and `std::expected`
(C++23).

An ID like `18446744073709551617` won't fit in a signed 64-bit integer.
The digits are still there. With C++14 and the
[Boost.Int128 specialization](@ref boost_int128) in your application,
you can read them directly.

\snippet{trimleft} tests/boost_int128.cpp Boost Int128 Usage

## Files, streams and strings

- Pass a path or an input stream to csv::CSVReader. Keep a borrowed
  stream alive for the whole read. For CSV text, csv::parse() makes
  its own copy. With `csv::parse_unsafe()`, keep the original bytes alive
  and unchanged until you've finished reading.
- For headerless text, use csv::parse_no_header(). String literals
  support `_csv` and `_csv_no_header`. To turn CSV text straight into a
  vector of records, use `csv::deserialize<Trade>(text)`.
- Set the delimiter, quoting, trimming, column names and variable-width
  row policy with csv::CSVFormat. See the
  [format examples](https://github.com/vincentlaucsb/csv-parser#specifying-the-csv-format).
- Inspect csv::CSVReader::get_format(), csv::CSVReader::get_col_names(),
  csv::CSVReader::utf8_bom() and csv::CSVReader::n_rows() for the
  resolved format and progress so far. csv::get_file_info() scans a
  file for its full row count. csv::get_col_pos() finds a column by name.

## Edit and analyze a table

A csv::DataFrame keeps rows from a file, csv::CSVReader or batch in memory. For
a large file where you only need a few pages, the optional
[file-backed editor](@ref indexed_editor) lets you change cells and
save a new file without keeping every decoded row.
[Try it on your own file](web-viewer/). Quail CSV runs in your browser
and works offline once the app is cached.

- **Build a frame.** Use `csv::DataFrame<>` for positional access or
  [choose a key](@ref dataframe_keys) with csv::DataFrameOptions.
  csv::DataFrame::try_create() works in either exception mode.
- **Inspect the table.** Check `n_rows()`, `n_cols()`, `empty()`,
  `has_column()` and `columns()`. Iterate over rows with a range-based `for`.
- **Look up a row.** For integer keys, `employees[12345]` looks up the
  employee ID and `employees.at(0)` gets the first row. Use `contains()`
  to check for a key. For explicit errors, use `try_contains()`, `try_find()`
  or `try_at()`.
- **Work with a column.** Get a view with `column_view()` or
  `try_column_view()`. Use `column<T>()` to copy values into a vector.
- **Edit cells.** Assign through a csv::DataFrameRow or csv::DataFrameColumn.
  Checked edits use `try_field()` and `try_assign()`. Rows and columns
  support `try_erase()`.
- **Analyze the results.** Use `group_by()` to collect row positions by
  column or by a key you compute. For larger jobs, infer column types
  with `csv::csv_data_types()` or
  [summarize columns in batches](@ref high_performance_etl) with
  `csv::chunk_parallel_apply()`.

## Write CSV and TSV

Use csv::make_csv_writer() or csv::make_tsv_writer() for a stream.
The [CSV writing guide](@ref csv_writing_guide) covers containers,
tuples, custom delimiters and [mapped records](@ref writing_records).

- Use `writer << row` or `writer.write_row(...)` for a single row.
  `writer << frame` includes the header. In C++20, `write_rows()` appends
  data rows only.
- For checked writes, use `try_write_row()`, `try_write_frame()` or
  `try_write_rows()`. Finish with `try_flush()` or, for a file opened with
  `try_open()`, `try_close()` to catch buffered I/O failures.

## Frequently asked questions

### How does the reader guess the delimiter and header?

For each candidate delimiter, the reader groups sampled rows by field count
and scores each group by multiplying its field count by its row count.
The delimiter with the highest score wins. The first row becomes the
header if it has at least as many fields as the winning group. Otherwise,
the reader uses the first row in that group.

### Is the parser thread-safe?

The reader can use several parser workers. Give each csv::CSVReader one
consumer. Don't read, move or destroy the same reader concurrently.
csv::CSVReader::speculative_diagnostics() gives you a consistent snapshot
even while a background worker finishes a window.

You can share a saved csv::CSVRow for reading. Give each thread its own
csv::CSVField object because conversions use a cache. Each call to
`row[i]` gives you a fresh one. See the [ETL guide](@ref high_performance_etl)
for parallel column processing.

### Where do I find the implementation notes?

[Internal / Deep Dives](@ref internal_deep_dives) follows a field through
the parser and explains how the reader hands work between threads.
