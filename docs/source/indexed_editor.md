# File-backed CSV editor {#indexed_editor}

Enable the optional CMake target in a source checkout and link it to your
application. It uses the normal compiled CSV library and requires C++11 or
newer. The extras header is distributed separately from the amalgamated
`csv.hpp`.

```cmake
set(CSV_BUILD_INDEXED_EDITOR ON CACHE BOOL "")
add_subdirectory(csv-parser)
target_link_libraries(my_app PRIVATE csv_indexed)
```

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
