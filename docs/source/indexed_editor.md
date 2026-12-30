# File-backed CSV editor {#indexed_editor}

[Open a file in Quail CSV](web-viewer/) to try the index in your browser.
You can jump to any indexed row while the rest of the file loads, edit
a cell and download a copy. The file stays on your device.

Enable the optional CMake target in a source checkout and link it to your
application. It uses the normal compiled CSV library and requires C++11 or
newer. The extras header is distributed separately from the amalgamated
`csv.hpp`.

```cmake
set(CSV_BUILD_INDEXED_EDITOR ON CACHE BOOL "")
add_subdirectory(csv-parser)
target_link_libraries(my_app PRIVATE csv_indexed)
```

## Editing with csv::Document

Include `<csv_document.hpp>` and use `csv::Document`
for positional DataFrame editing. The same row lookup, cell assignment
and insertion expressions work on a resident `csv::DataFrame<>`.

The earlier `<indexed_data_frame.hpp>` include still works.
`csv::IndexedDataFrame<>` and `csv::IndexedCSVEditor` are aliases for
`csv::Document`. Use `csv::IndexedCSV` for direct control of the lower-level
record index.

\snippet tests/document/test_document.cpp Document Example

`empty()` discovers at most one data record. Positional reads and
`read_rows(offset, limit)` advance as far as the requested range, or
until EOF. For a viewport, use `available_rows()` and `complete()`
to report progress. Calling `n_rows()` or `size()` obtains the exact
count and can finish a full scan or report an I/O error. An indexed
frame keeps one index entry per original row, even when no pages are
live. The caller must serialize access and keep the file unchanged.

For incremental scan progress, read `indexed_bytes()` and `source_bytes()`
between calls to `advance()`. These counters use original source offsets
and ignore pending edits. Neither advances the index. Use `complete()` to
confirm EOF even when the final record has no newline.

A row or cell holds its parsed data across cache eviction, so keeping
many proxies alive can retain more memory than the page cache. Keep the
frame alive too. Structural edits and frame moves invalidate existing
proxies. A retained cell reads its snapshot, while a fresh lookup on
the same row observes subsequent cell edits. A string view obtained
from a cell borrows that cell's backing.

`columns()` and `n_cols()` reflect the widest record discovered so far.
The reference returned by `columns()` borrows the current labels. Copy
any names you need to keep across column edits or operations that may
discover a wider record, including page reads and exact row counts.
Extra fields have empty labels until renamed. Address duplicate or
unnamed columns by position. A short record exposes missing fields as
empty cells through row proxies. `read_rows()` retains the individual
record widths. After a column edit, projected rows keep their original
byte offsets and report a raw length of zero. Inserted rows report zero
for both. Inserting a row requires one value for each currently
visible column. Inserting at the end of the indexed prefix precedes
undiscovered records. To append to the file, insert at `n_rows()`.

Column insertion and deletion finish indexing to resolve the physical
width. An inserted column has one default plus sparse overrides.
`write()` and `write_and_open()` copy clean spans for unchanged layouts.
A structural column edit instead streams projected pages in the source
dialect. The output is an ordinary CSV. Headers after a preamble and
externally supplied column names currently reject structural saves
before creating an output file. Headerless input stays headerless.
A rebased frame reads the serialized output, so purely in-memory labels
for headerless files do not persist. For a separate export using a
writer's own dialect, `writer << frame` writes the full visible header
and all visible cells, including missing fields as empty values.

When adding the first data row to a header-only file, the editor closes
an unfinished quoted header field before writing the row separator.
With `header_row(0)`, an empty or BOM-only file gets an empty header
record. If the configured header follows a preamble and is missing, the
save reports `InvalidFormat` before creating a destination.

Both exception modes support `Document::try_create(path, error,
format)`, `try_at()`, `try_field()`, `try_assign()`, `try_n_rows()`,
`try_write()` and the other checked methods. Check `CSVError` after
each operation. The indexed provider supports positional editing.
Keyed construction, grouping and column analytics remain available
on resident frames.

### Upgrading resident DataFrame users

Rebuild compiled consumers together. `DataFrame<Key>` keeps its resident
storage, but the new defaulted storage parameter changes the C++ type's
linkage. For a template that accepts only a single-parameter class template,
pass a one-parameter alias such as
`template<class Key> using Resident = csv::DataFrame<Key>;`.
Positional operations are inherited. Code that deduces the class of a
pointer to one of these members can now see the base class.

### Save progress

`write_and_open(path, observer)` and `try_write_and_open(path, error, observer)`
accept an optional `csv::SaveObserver`. The observer receives a
`csv::SaveStage`, a completed count and a total. `Indexing` counts input
bytes, `Writing` counts logical data rows and `Reindexing` counts output
bytes. A stage may be skipped. Reset the displayed count on a stage change
and handle a zero total for empty input.

The observer runs synchronously on the saving thread. Do not reenter the
document from it. For a polling UI, publish a synchronized copy of all three
values. Check the save result separately before adopting the output.

### Storage provider contract

`DataFrame<Key, Storage>` adapts a checked provider at compile time. Its
public provider API is inherited. The provider supplies `row_type`, const
and mutable `try_at(index, error)`, `try_empty(error)`, `try_n_rows(error)`,
`n_cols()`, `columns()`, and checked row and column insertions including
`try_append_column(name, default_value, error)`. Its row and cell handles
choose their own ownership policy. A provider written for `CSVWriter`
must supply rows with `size()` and checked fields with `get_sv()`.
The default storage specialization keeps eager materialization,
direct vector access and borrowed row proxies. Neither indexed code
nor an indexed library dependency is required by the default frame.

## Low-level indexed editor

Use `<csv_indexed.hpp>` for direct control over the indexed prefix.
Its page reads consume only previously indexed rows.

```cpp
#include <csv_indexed.hpp>

csv::CSVFormat format;
format.header_row(0).delimiter(',');
csv::IndexedCSV sheet("data.csv", format);

sheet.advance(100);
const auto first_page = sheet.read_rows(0, 100);
if (!first_page.empty()) {
    sheet.set_cell(0, 0, "updated");
}

// Completes the source index and returns a clean editor over the new file.
auto saved = sheet.write_and_open("data.edited.csv");
```

`advance(n)` indexes up to `n` records through `CSVReader`. It may read a
parser window ahead of the returned rows. Use `row_count()` for the indexed
and inserted rows currently visible, and `complete()` for whether EOF has been
confirmed. Reading a page beyond the indexed prefix returns only the currently
available rows. A call that reads exactly its requested row count may require
one more advance to confirm EOF.

On a 64-bit build each indexed record uses 16 bytes before allocation overhead,
including its offset, raw length, and physical field count. The first page comes
directly from the sequential reader, with a startup cache capped at 500
records and a 1 MiB target. A larger advance skips the startup cache. Later
pages use a bounded cache of parsed rows that share the backing bytes. Row
insertions, deletions, moves, and swaps split or join ranges of stable row
identities. A cell edit stores an overlay keyed by row identity and physical
column. Restoring a value already present in an original field drops its
overlay. An insertion at the end of a partial index stays ahead of as-yet
unindexed rows.

`read_row()`, `read_original_row()`, and the entries in `read_rows()` and
`read_original_rows()` return `CSVRow` values. Clean rows report the original
`byte_offset()` and `raw_length()`. Edited snapshots keep the source offset
and return zero length. Inserted rows return zero for both. Saving still
copies unchanged spans directly from the file and writes edits in the
source dialect. Keep the `CSVRow` alive while using
field views obtained from it. The editor can advance, evict its cache, or close
while a caller still owns returned rows. `read_cell()` reads one field and
applies its overlay without building a row snapshot.

`column_names()` retains the parsed source header, including blank and duplicate
names. `field_count(row)` preserves each row's physical width, even when shorter
or wider than the header. `column_count()` reports the widest header or row
observed, including edits, and can grow as more records arrive. It does not
shrink until the editor is rebased or reopened. Applications can identify
columns beyond the original header width and supply their own names.

`write()` and `write_and_open()` create a new file exclusively. They preserve
the source prefix and UTF-8 BOM, copy clean byte ranges, and encode changed
records in the resolved dialect. They adjust record boundaries as needed after
insertions, deletions, and moves. `write_and_open()` builds a complete, clean
index for the result during the write. On failure the caller owns any partial
destination. To publish an output over the original source, write to a
temporary sibling path first and use the application's atomic replacement
policy. Call `rebind_source()` on the rebased editor when the output path
changes.

The caller serializes operations and keeps the source bytes stable. If an
external editor changes the source, open a fresh index. If only the pathname
changes, `rebind_source()` updates it without I/O, preserving edits and
progress. This requires the same bytes at the new path.

With compiler exceptions disabled, use `try_open` and the corresponding
`try_*` methods with `CSVError`. `try_advance` reports the records indexed
before an error, after which the editor refuses to write a partial scan. The
checked operations also work with exceptions enabled.
