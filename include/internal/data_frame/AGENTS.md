# DataFrame Agent Notes

This folder implements the `csv::DataFrame` family. The public types stay in
namespace `csv`; the folder split is for maintainability, not a namespace move.

## Storage Model

`DataFrame` delegates storage operations through private
`internals::data_frame::DataFrameStorage`. Load its published dirty pointer
once per selection with acquire ordering. Null selects the clean backing.
Keep ownership in a separate `unique_ptr` and never read it on the concurrent
read path. State checks belong only in storage, never in facade features.
`CleanDataFrame` owns the native `std::vector<CSVRow>` and physical column names.
`DirtyDataFrame` owns visible names, sparse overlays, and column mapping.
Clean reads access parsed rows directly, without overlay slots or mapping.
Do not turn normal row/cell access into a
columnar abstraction just to make structural edit implementations symmetric.

The guiding rule is:

> Use the cheapest reliable operation that preserves visible semantics and
> keeps ordinary row access simple.

Current structural edit strategy:

- Cell assignment activates dirty handling lazily. Taking mutable row/cell
  proxies leaves clean storage untouched and allocates no overlays.
- Row insert/erase delegates to the active concrete backend. Dirty handling
  shifts overlay slots alongside native rows; row and slot capacity is prepared
  before committing keyed insertion metadata.
- Column insert builds fresh owned row storage from visible values, without CSV
  serialization or reparsing. Shared backing chunks avoid allocation per row
  and preserve empty values and zero-column row cardinality. Successful
  materialization returns the selector to clean handling. `DirtyDataFrame`
  owns schema validation, key-column remapping, and row rebuilding, including
  structural insertion into an otherwise clean frame.
- Column erase is a soft delete: visible column names and the
  logical-to-physical column map change, while underlying `CSVRow` storage stays
  intact.

If repeated column erases need cleanup later, prefer an explicit
compaction/materialization API over adding hot-path indirection for all access.

## Editing Rules

- Keep `DataFrameRow::erase()` and `DataFrameColumn::erase()` behavior aligned:
  structural mutation invalidates outstanding row, column, and cell proxies.
- Do not allow erasing a column-keyed frame's key column unless the keyed lookup
  contract is redesigned at the same time.
- When column visibility changes, keep `columns()`, `n_cols()`, `index_of()`,
  row conversion, JSON, writer output, `column()`, and `column_view()` aligned.
- Preserve the original `ColumnNamePolicy` when rebuilding visible column names
  or reparsing materialized rows.
- Sparse overlays are keyed by physical column index. Any feature that changes
  physical row storage or logical-to-physical mapping must account for existing
  overlays.
- Stored keys identify rows independently of key-column cell edits. Structural
  materialization must preserve those keys, including custom-function keys.
- `csv::string_view` keys must be copied into private owned key storage before
  replacing parsed rows, and the cached key index must be invalidated when views
  are retargeted. Owning-key types use a compile-time no-op storage policy.
- Row proxies resolve current editing state when constructing cells; never
  capture overlay allocation history as the authority for later row access.
- Selection shares parsed rows but snapshots overlays independently and keeps
  the visible column mapping. Never reconstruct a logical frame solely from
  `get_underlying_row()`: it omits edits and includes hidden columns.
- First-edit promotion fully constructs the dirty backend and slot array before
  release publication. Retain the clean backing object so readers that loaded
  the old backend can finish without per-read locking. Bind mutable cells to the
  stable selector, not to whichever concrete backend was active at capture.
- Structural operations and moves require exclusive access. Successful column
  materialization may retire dirty state; ordinary cell edits retain row locks.
- DataFrame iterators should follow the library's cached-proxy convention:
  store the current proxy inside the iterator and expose `operator*` /
  `operator->` reference-like access, as `CSVReader` does. `CSVRow` field
  iterators produce values with logically const reads; see ../ARCHITECTURE.md.

## Test Expectations

Keep the `data_frame_test` suite in [tests/data_frame/](../../../tests/data_frame/).
Use `test_data_frame.cpp` for general behavior, `test_data_frame_dirty.cpp`
for storage transitions and edit preservation, and `test_data_frame_etl.cpp`
for batch and parallel operations. Also check `tests/test_write_csv.cpp`
when row-like output or `to_sv_range()` behavior changes.

Structural edit tests should cover:

- keyed and unkeyed frames
- sparse edits before the structural edit
- row conversion / writer output
- JSON output
- column lookup by name and index
- attempts to mutate through const proxies
