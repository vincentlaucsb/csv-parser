# Customizing reflection {#customizing_reflection}

Your supplier calls it `ticker`. Your code calls it `symbol`. You can keep
both names.

If you're building with C++26 reflection, csv::CSVReader matches headers
to public data members by name, in any column order. The compiler and
standard library both need reflection support. For example, build the
library and your program with `-std=c++26 -freflection` on GCC 16.
The library defines `CSV_HAS_REFLECTION` when support is available.

On C++11 and up, you can also [map the fields explicitly](@ref typed_record_reads).

## Rename or skip a member

\cpp26

Use `[[=csv::Rename("ticker")]]` when all your files use that spelling.
Mark a member `[[=csv::Transient]]` to leave it out of both reads and
writes. Here `scratch` keeps its initial value.

\snippet{trimleft} tests/bound_reads/test_typed_reads.cpp Annotated trade

With the header `price,ticker,quantity`, you can iterate over trades
directly.

```cpp
for (const auto& trade : reader.rows<AnnotatedTrade>()) {
    std::cout << trade.symbol << ' ' << trade.quantity << '\n';
}
```

If you prefer to reuse an existing object, call `reader.read_row(trade)`.
The writer uses declaration order, so the output header is
`ticker,quantity,price`.

Reflection looks at direct, non-static data members. Each mapped
member must be writable and have a supported type, such as a number,
`std::string`, `csv::string_view` or a supported `std::chrono` type.
Mark any bit fields or unsupported members transient.

## Override a header for one file {#binding_header_names}

\cpp26

Say one feed labels its price column `Unit Price ($)`. Leave the type
alone and pass `csv::rename` to `bind_record()`. A name supplied at the
call site takes precedence over a `Rename` annotation.

\snippet{trimleft} tests/bound_reads/test_bound_reads.cpp Reflected trade declaration

Here's the checked version for an open `reader` and a `csv::CSVError error`.

\snippet{trimleft} tests/bound_reads/test_bound_reads.cpp Reflected trade header override

Check `error` before reading. Each successful
`reader.try_read_row(binding, error)` then fills `trade`. The other columns,
`id` and `symbol`, still match by name. Keep `trade` alive while using the
binding. With exceptions enabled you can use `reader.bind_record(trade, ...)`
and `reader.read_row(binding)`.

## Include private members

\cpp26

For a class you own, `[[=csv::Reflectable]]` lets the reader and writer
access non-public members. These private names end in underscores, so
the annotations give them the names used in the file.

\snippet{trimleft} tests/bound_reads/test_typed_reads.cpp Private trade

For a type you can't annotate, `reader.try_read_row_forced(trade, error)`
or `reader.try_bind_record<true>(error, trade)` opts in for one read or
binding. There are also `try_read_chunk_forced()` and, with exceptions
enabled, `deserialize_forced<T>()`. Defining `CSV_ALLOW_PRIVATE` across
the build grants access to every reflected record. Use these options
only when you know which members can be safely read and written.

## Map columns explicitly with record_traits {#typed_record_reads}

You can use `csv::record_traits` in C++11 and later to pick columns by
name or by zero-based position. A specialization takes precedence over
automatic reflection and its annotations. Call `bind` once with all the
columns you want. Members left out of the mapping keep their values
when you read into an existing object.

\snippet{trimleft} tests/bound_reads/test_typed_reads.cpp Typed trade declaration

\snippet{trimleft} tests/bound_reads/test_typed_reads.cpp Typed trade column mapping

With the header `price,ticker,quantity`, this maps `ticker` to `symbol`
and reads `quantity` from the third column. If that column might move,
use `csv::column("quantity", &TypedTrade::quantity)` instead. Giving
every column a name also lets the
[writer generate a header](@ref writing_records).

## Iterate, collect or reuse a record

With either mapping, you can loop over `reader.rows<TypedTrade>()` or
pass its iterators to a container constructor.

```cpp
auto rows = reader.rows<TypedTrade>();
std::deque<TypedTrade> trades(rows.begin(), rows.end());
```

The range is single-pass. Keep the reader alive while using it.
`rows<T>()` requires a default-constructible, copyable record.
Starting or advancing the range consumes the same input as ordinary
and bound reads. Read and conversion errors propagate as exceptions.

For a vector, use the [direct constructor](@ref collect_rows).

\snippet{trimleft} tests/bound_reads/test_typed_reads.cpp Typed vector construction

Use `std::string` for text you keep. A mapped `csv::string_view` can
expire on the next successful direct typed read, including an iterator
advance, or when the reader state is destroyed. For `*it++`, the previous
record's text stays valid until the following successful direct typed
read. Copying a view into a container doesn't extend its lifetime.

For a reusable destination, call `reader.read_row(trade)`. The checked
version works with or without exceptions on an [open reader](@ref no_exceptions).

```cpp
csv::CSVError error;
TypedTrade trade{};
while (reader.try_read_row(trade, error)) {
    std::cout << trade.symbol << ' ' << trade.quantity << '\n';
}
if (error) std::cerr << error.message() << '\n';
```

A false result with a clear error means EOF. Both EOF and CSV errors
preserve the mapped destination. See [bounded reads](@ref row_batches)
to process several records at once.

## Construct a record yourself

For an immutable record or a computed field, define
`static Trade from_csv_row(const csv::CSVRow& row)` on `Trade`. A reader
uses this factory in preference to traits and reflection. The factory
gets the entire row and handles conversions and validation itself.

Use `reader.deserialize<Trade>()` to collect the remaining records or
`csv::deserialize<Trade>(text)` for CSV text. With C++17 or later,
`reader.try_read_record<Trade>(error)` returns an optional record.
An empty optional with a clear error means EOF. To read into an existing
object with `read_row(trade)`, the factory result must be assignable.
