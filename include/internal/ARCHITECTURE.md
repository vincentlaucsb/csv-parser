# Internal Architecture {#internal_architecture}

See the [workflow diagrams and dispatch matrix](https://github.com/vincentlaucsb/csv-parser/blob/master/docs/architecture/paths.md)
for the versioned read paths and the [maintenance rules](https://github.com/vincentlaucsb/csv-parser/blob/master/include/internal/AGENTS.md).
PR diagrams and performance tables compare master with the full PR head.
[SIMD classification](https://github.com/vincentlaucsb/csv-parser/blob/master/include/internal/simd/scan.hpp) feeds both the DFA skip and the
[SIMD parser](https://github.com/vincentlaucsb/csv-parser/blob/master/include/internal/simd/blocks.hpp) on AVX2, SSE2 and NEON builds. It scans
two native vectors at a time. It skips ordinary text and searches only
for quotes inside quoted spans. Line masks are extracted on demand.
The scanner and [doubled-quote decoder](https://github.com/vincentlaucsb/csv-parser/blob/master/include/internal/simd/quotes.hpp) share the
resolved dialect. The block parser calls the selected output policy
directly. It returns the row offset, field count and first uncommitted
byte to the scanner, which owns the state across chunks.
The [trace explorer](trace.html) shows how serial bound reads reuse
unconsumed separator masks within the same input window.
Follow the [hot path guidance](https://github.com/vincentlaucsb/csv-parser/blob/master/include/internal/AGENTS.md#hot-paths-and-indirection)
when routing fields directly to the selected output policy.

This document describes the high-level architecture of the CSV parser internals and how major classes interact.

Scope:
- Internal component responsibilities
- End-to-end data flow
- Core invariants for safe changes
- Where to add tests for subsystem changes

For queue synchronization protocol details, see THREADSAFE_DEQUE_DESIGN.md.
For a narrative byte-to-field walkthrough, see JOURNEY_OF_A_CSV_FIELD.md.
For AI-agent workflow and guardrails, see ../../AGENTS.md and ../../tests/AGENTS.md.

## 1. System Shape

Both input sources feed the same streaming reader.

1. A native file uses `MmapSource`. Borrowed streams, owned streams and
   the Emscripten filename constructor use `StreamSource`.
2. The read driver requests a preview, checks the encoding and resolves
   the format. It keeps the unread bytes for the first parse.
3. The window parser selects the scanner and scheduling strategy. For
   ordinary reads, the scanner emits rows into the reader's queue.
4. Consumer APIs expose rows and fields lazily.

## 2. Major Components

### API-facing core

- CSVReader
  - Orchestrates parser lifecycle, worker cycle, and row retrieval.
  - Holds parser, queue, format, and terminal operational-error state.

- [CSVReadScheduler](https://github.com/vincentlaucsb/csv-parser/blob/master/include/internal/parser/scheduler.hpp)
  - Runs tasks inline by default. Only background readers allocate a
    coordinator when the driver resolves the format. Threadless builds
    omit the coordinator entirely.
  - The first asynchronous request starts the thread. A reader move
    stops the source thread and transfers coordinator ownership, including
    any pending exception, alongside the queues. A later request can
    restart the thread without allocating another coordinator.

- CSVRow
  - Owns a decoded record through a shared arena block.
  - Resolves field slices and supports index/name access.
  - Forward and reverse field iterators share value-returning navigation
    in `iterator.hpp`. Each concrete type defines its own direction and
    keeps the original row span alive.

- CSVField
  - Field-level typed conversion facade.
  - Defers conversion work until requested.

- CSVFormat
  - Parse configuration (delimiter/quote/trim/header/chunk size/policies).
  - Runtime threading can be disabled per reader with `CSVFormat::threading(false)`.

- DataFrame
  - `DataFrame<Key, Storage>` selects storage at compile time. The default
    specialization keeps the resident implementation described below.
    `FrameAccess` delegates positional operations to the selected frame.
    The [optional Document provider](https://github.com/vincentlaucsb/csv-parser/blob/master/extras/csv_document.hpp)
    supplies indexed pages, sparse edits and save operations. See
    [indexed access and ownership](https://github.com/vincentlaucsb/csv-parser/blob/master/docs/architecture/paths.md#indexed-documents).
  - Batch-oriented facade over `CSVRow` objects with keyed access, sparse edit
    overlays, column views, and row-like writer compatibility.
  - Public types remain in namespace `csv`, while implementation headers are
    split under `include/internal/data_frame/` to keep each proxy/helper focused.
  - Iterator APIs follow the library's cached-proxy convention: iterators store
    the current proxy and expose reference/pointer-like `operator*` and
    `operator->`, as `CSVReader` does. `CSVRow` field iteration instead returns
    temporary field values, as described below.
  - The indexed proxy iterator in `iterator.hpp` assigns the row proxy
    by value. A column rebinds the cached cell in place on each read,
    even at the same position. Edited text is copied under the overlay
    lock once per dereference and can reuse the cell's string capacity.
    Postfix movement copies only the position and accessor state.
    Indexed text reads reuse the physical column and overlay from the
    checked binding. Neither path caches a binding across edits.
  - DataFrame is deliberately row-backed. Structural edits use the simplest
    reliable strategy for each operation instead of forcing a uniform storage
    abstraction: row insert/erase mutate row vectors directly, column insert
    materializes visible rows into fresh row storage, and column erase hides the
    visible column with a logical-to-physical mapping while keeping underlying
    `CSVRow` storage intact.

### Parsing core

- CSVScanner and CSVParserCore
  - The byte scanner owns DFA state, physical field count, and record offsets.
    It reports completed fields and records to a compile-time output policy.
    Keep the tested byte transitions in the switch. The [DFA maintenance rule](https://github.com/vincentlaucsb/csv-parser/blob/master/AGENTS.md#protected-parser-dfa-loop)
    applies across serial and speculative reads.
  - CSVParserCore uses the row output policy to build owning CSVRow values. The bound
    output policy stages typed values for selected fields as the scanner
    completes them.
  - Receives source windows after the driver checks the preview for a BOM.
  - Pass a sink to `parse_chunk` and keep it alive through `end_feed`.
    `ParserChunkOptions` supplies the initial DFA state and absolute
    source offset. Both default to a fresh scan at byte zero. Use the
    returned `ParserChunkResult` for the ending state and complete prefix
    before EOF handling. The scanner starts each chunk independently.
    `WindowParser` tracks a split CRLF across windows and clears the
    pending LF check when the driver replays a record.
  - Receives a view and an owner so it can scan either kind of input.

- ReadDriver
  - Owns the input source and a `WindowParser`. Checks the preview,
    resolves the format, tracks the unread window and retries incomplete
    records. The source handles only input and buffer lifetimes.
  - Keeps the resolved delimiter, trim flags and SIMD sentinels for
    sampling and direct typed reads. Only the scanners own row writers.

- speculative/chunk_parser.hpp
  - Compatibility include for speculative chunk helpers.

- speculative/chunks.hpp
  - Chunk results carry an output-specific batch and raw prefix/suffix fragments.
    Corrected chunks and assembled records use the same parser as worker output.

- speculative/scanner.hpp, speculative/validator.hpp, speculative/parallel_parser.hpp
  - Speculative scanner, row-fragment validation/repair, and optional threaded chunk parser.
  - Speculative-only helpers live under `csv::internals::speculative`.
  - Parallel parsing needs threads, a pool with multiple workers and
    at least two slices. The WebAssembly bridge enables the scanner
    and validator alone with `CSV_ENABLE_SPECULATIVE_SCAN`.
  - For packed rows, bound records and compact callback batches,
    [parallel_for_ordered](https://github.com/vincentlaucsb/csv-parser/blob/master/include/internal/parallel/indexed_task_pool.hpp) lets the
    coordinator validate and publish consecutive ready slices while
    other workers finish the window. It releases the pool mutex before
    validation and drains all workers before returning.

- parser/window_parser.hpp
  - The driver passes `WindowParserArgs` to the factory, which
    selects eager or lazy classification once. The factory and constructor
    borrow settings only during construction. See the
    [constructor argument guidance](https://github.com/vincentlaucsb/csv-parser/blob/master/include/internal/AGENTS.md#constructor-arguments).
  - Chooses serial or speculative execution from the same format and window
    criteria for ordinary rows, bound records and compact callbacks.
    This is the sole window dispatch point. One-worker and short windows
    stay local. Workers fill each speculative slice with the requested
    record type. Validation and repair precede transfer to the shared queue.
    Only the caller commits a validated record to its destination variables.
  - Handles a CRLF split across windows, including retries when a bound
    destination throws. Each scanner writes directly to its selected sink.

- [Input sources](source/)
  - `MmapSource` remaps a file from the first unread byte.
  - `StreamSource<TStream>` carries an unfinished record forward. It
    reuses the buffer only while the source has exclusive ownership.
  - `StringViewStream` adapts borrowed text to the same stream path.
  - [window.hpp](source/window.hpp) describes a view into the input,
    its absolute position and the owner that keeps its bytes alive.

### Internal storage and transport

- RawCSVData
  - Owns a stable block of packed records, a column-name handle and a lazy
    JSON converter. It has no input owner.
  - Stores the source window's absolute start. Each parsed row adds its
    local start for `byte_offset()` and reports the original `raw_length()`.

- ReaderQueue<CSVRow>
  - Owns a SingleThreadDeque for local rows and detached batches. Only a
    background coordinator needs a ThreadSafeDeque for producer handoff.
  - [ThreadSafeDeque](https://github.com/vincentlaucsb/csv-parser/blob/master/include/internal/thread_safe_deque.hpp) publishes singleton and
    vector batches through the same locked append. A chunk read detaches
    a vector with its cursor or gathers a bounded run of singletons using
    the same locked drain as `RowCollection::drain_front`.
  - The driver chooses background handoff once when it resolves the
    format. A complete preview with one worker uses synchronous ordinary
    and bound reads. The queue preserves that choice across reader moves.
    The public format retains the caller's threading preference.
  - Synchronization protocol is documented in THREADSAFE_DEQUE_DESIGN.md.

### Relationship diagrams

Both constructors select a source once. The driver requests bytes from
that source and passes windows to the parser.

```text
CSVReader
  ├─ CSVReadScheduler
  └─ ReadDriver
       ├─ Source (MmapSource or StreamSource)
       └─ WindowParser
            ├─ serial row scanner
            ├─ bound scanner on demand
            └─ speculative parser and task pool on demand
```

### Record ownership

Each ordinary scanner has a `PackedWriter`. It writes directly into a block
shared by completed rows and field iterators. DataFrame reconstruction uses
the same writer. Only a record still under construction can move.

```text
source window ── scanner ──> packed records in RawCSVData
                       └──> source offsets and lengths in CSVRow
CSVRow or field iterator ──> shared block
CSVField ──> borrowed range inside one record
```

The queue publishes each completed record before the consumer can see it.
The producer continues in disjoint space. Releasing the last row or iterator
can free its block independently of the source window. A field alone cannot
extend that lifetime.

## 3. End-to-End Flow

Source bytes -> parser chunk read -> parse loop -> packed record -> CSVRow enqueue -> CSVReader read_row / iteration -> CSVField access/conversion

Operationally:

1. CSVReader starts a read cycle with current chunk size.
2. `ReadDriver::next(bytes)` requests input and passes a window to `WindowParser`.
3. Queue buffers rows for consumer-side retrieval.
4. CSVRow locates the decoded field by index. CSVField performs lazy scalar
   classification unless the scanner already classified it.
5. CSVReadScheduler signals worker completion and transfers errors back to the
   consumer side. When `CSVFormat::threading(false)` is active, the same parse
   cycle runs synchronously on the caller thread and speculative parsing is
   disabled. In thread-enabled builds this runtime opt-out still uses
   the same `SingleThreadDeque<CSVRow>` as a compile-time threadless build.
   The driver binds the output at initialization. The window parser selects
   the matching scanner specialization once per window, so row emission
   always calls a concrete queue. A background coordinator uses
   `ThreadSafeDeque` even with a single parser worker. The consumer drains
   detached batches with the same vector cursor used by synchronous reads.

### Record mappings

The reader and writer share compile-time record discovery under
`csv::internals::reflection`. Public customizations remain in `csv`.

- [traits.hpp](https://github.com/vincentlaucsb/csv-parser/blob/master/include/internal/reflection/traits.hpp) checks factories and mappings.
  A static `from_csv_row` takes precedence for reading and consumes
  ordinary rows. A batch uses the ordinary queue and calls the factory
  on the caller thread after consuming each accepted row. If the factory
  throws, earlier records stay in the output and the remaining rows
  stay queued. A const `to_csv_fields` takes precedence for writing.
  Only a factory with `csv_header()` supplies a factory header.
- Otherwise [visitation.hpp](https://github.com/vincentlaucsb/csv-parser/blob/master/include/internal/reflection/visitation.hpp) calls
  `record_traits<T>::columns` in every supported standard. The order of
  the descriptors controls serialization. The header visitor checks
  every selector in the binding before emitting names. A positional
  selector rejects the header without affecting data row writes.
- Without a specialization, [metadata.hpp](https://github.com/vincentlaucsb/csv-parser/blob/master/include/internal/reflection/metadata.hpp)
  discovers direct members in declaration order on reflection-capable
  C++26 builds. It skips `Transient` and uses `Rename` or the identifier.
  An explicit `bind_record` requests reflection directly and a call-site
  `rename` wins over an annotation. Non-public fields require
  `Reflectable`, `CSV_ALLOW_PRIVATE` or the operation's private access
  override. A mapping must be eligible as a whole.

The same member pack drives three visitors. The reader constructs
descriptors with owned names when it configures a mapping. The writer
reads reflected values directly and visits static names separately.
It includes the shared record headers without pulling in the binding
engine, scanner or queues. The explicit traits path still uses the
descriptors supplied by the customization.

Read and write eligibility are checked independently. A factory can
provide just one direction. For example, a record with only a read
factory can still use explicit columns for writing. The reader keeps
schema resolution in `csv_binding.hpp`. The shared headers need only
forward declarations of the row, schema and error types.

### Bound reads

The reader resolves the CSV format before configuring a binding. Named
selectors resolve against the reader's column names. Positional selectors
address zero-based physical columns. Both consume the same data records as
ordinary reads, including the first record when configured with `no_header()`.

A bound read stages only selected fields and applies the reader's row-width
policy. The caller's destinations are updated in binding argument order after
validation and conversion succeed.

The binding plan orders selected slots by physical column. A complete
one-to-one mapping can read a whole unquoted record. Matching order
inlines the conversions. A permutation calls the same typed readers
through the slot array. If a record attempt fails, the CSV scanner
restarts that record. Serial reads may retry the specialization on the
next record. A speculative worker uses the scanner for the rest of
that slice, after first establishing a reliable record boundary.

The scanner supports individual scalar advances on every mapping,
including sparse selections and speculative repairs. A slot with one scalar
destination can stage an unquoted value and advance directly to a verified
boundary. Strings, duplicate destinations, quoted fields and failed
prefixes use the normal field span. The next eligible column can still
advance directly. Dialects that trim fields or allow structural bytes
within scalar tokens use span conversion throughout. Ordinary rows
compile out this dispatch.

With SIMD enabled, serial bindings use the same block
loop as unbounded reads. The row budget controls when to save the
remaining masks. BoundOutput still selects and stages fields. See the
[serial resumption diagram](../../docs/architecture/paths.md#serial-resumption).

Background bindings and compact callbacks share `next_staged_window`
in the [driver](parser/driver.hpp). It runs one local scan or releases
validated slices in order. Each caller keeps its own window budget.

Background reads publish batches through `ReaderQueue<T>`. For bound reads,
`T` holds the selected fields. The worker uses a reader-owned conversion plan
to stage records independently of the binding and caller destinations. Each
record carries its source offset and raw length. Selected `std::string` fields
own their bytes. A `csv::string_view` borrows the input, including the interior
of a quoted field without doubled quotes. On the first selected doubled quote
in a scan with views, `BoundOutput` attaches a `RawCSVQuoteArena` to the input
owner. Each scanner writes into its own arena, including during speculative
repair. Its input slice bounds all selected field lengths. Resuming a serial scan continues filling the same array. Switching
bindings does not invalidate a previous binding's retained handle.

A staged record with views retains one shared handle to the source or to the
arena and its source. A buffered ordinary row lends its existing `RawCSVData`
instead. Only successful publication replaces the binding's retained handle.
A small view can therefore keep an entire mapped or stream window alive.
The stream driver reuses a buffer only when it is the sole owner. Records
without views have no such handle and can reuse decoding scratch.

Serial bound reads stage one record at a time while borrowing the source
driver's active input window. Files and streams both retain the input window
until its queued records have drained. A mode switch resumes at the first
unread record's offset in those bytes. A width error uses that same span.

[Member callbacks](https://github.com/vincentlaucsb/csv-parser/blob/master/include/internal/csv_callback.hpp) drain buffered ordinary rows before
switching to direct scanning. A serial stop retains the driver suffix.
On-demand callbacks can drain validated prefixes as they arrive. For
void callbacks on large files the prefetch pipeline joins the current
window, then starts the next window if available before draining the
current queue.
Parallel stops retain validated [callback batches](https://github.com/vincentlaucsb/csv-parser/blob/master/include/internal/parser/callback_batch.hpp)
in the existing active queue slot without a binding plan. Another callback
continues at the saved batch index. Switching consumers instead restores
the resident input offset through the same hook used by bound reads.
The [dispatch diagrams](https://github.com/vincentlaucsb/csv-parser/blob/master/docs/architecture/paths.md) describe the
bounded and unbounded scanner paths and the limits on prefetching.

Direct typed reads retain the latest record mapping on `CSVReader` and share
the bound-read machinery and active queue. The mapping stores member pointers
and publishes into the destination supplied with each call. Typed iterators
use direct typed reads and consume the same cursor. Reader-owned storage for
published views lets them survive mapping changes until the next successful
direct typed read. Typed postfix increment uses a second publication slot to
keep the previous record's text alive through the advance. Slots are swapped
only after conversion succeeds, so failure and EOF preserve the published text.

Typed `read_chunk` uses that same mapping and worker-produced staged record.
The consumer detaches a batch through the same queue used by ordinary row
chunks. It checks width and conversion errors in stream order, publishes the
mapped members into a fresh record, and appends it to the caller's vector
with `push_back`. The vector controls its own growth. A partial batch leaves
the cursor at the first unread record, including when the caller switches
back to an ordinary row or a different mapping.

## 4. Key Invariants

### Internal names

The [source adapters](source/) use `csv::internals` directly. The driver
and window parser live in `csv::internals::parser`. Speculative helpers
use `csv::internals::speculative` to distinguish them from ordinary reads.

### Chunk boundary integrity

The default input limit is 10,000,000 bytes per parser worker. Ordinary
`CSVRow` reads request half of this through `next_rows()` so that the input
and decoded rows can coexist with lower peak memory. A file known to fit in the
full budget stays in a single window. If the first record exceeds
that request, `read_window()` retries at the full limit. Bound reads and
explicit byte requests keep their own window sizes. Setting
`chunk_size()` explicitly fixes the total window size. For packed rows,
bound records and compact callbacks, speculative slices are capped at
5,000,000 bytes (`CSV_CHUNK_SIZE_DEFAULT / 2`). This cap leaves the source
budget and single-worker reads unchanged. The coordinator joins records
across adjacent slices by extending a view into the same input. File
readers remap from the first incomplete record.
Stream readers retain that tail, move it to the start of a reusable buffer when
no bound views still refer to it, and fill the remaining space directly from the
stream. An unknown-length stream limits initial demand to at most 10 MB
under the automatic policy. The window can grow to fit a long record or
use the requested size once the stream reaches the speculation threshold.
A buffer still shared with caller-held bound views remains immutable. If a
full window cannot complete a record, the stream checks for EOF to distinguish
an exact-fit final record from a record exceeding the budget.

### Path parity

Mapped files and streams must produce the same rows, offsets and errors.

### Reader worker state during background parsing

A single-threaded application can still have two threads touching parser state.
The consumer may wake after rows have been queued and call metadata accessors
while `CSVReadScheduler`'s worker finishes the current source window. Queue
synchronization protects row transport; it does not by itself protect state in
the source, driver or window parser.

`CSVReader` intentionally has no public EOF accessor. Source exhaustion can be
observed while parsed rows remain queued, so it is not the same as reader
exhaustion. `has_next_row()` and `try_has_next_row()` answer whether a logical
row can be returned by driving `check_for_rows()` and taking a synchronized copy
of the queue front; a returnable row remains queued. Policy-excluded physical
records may be discarded while searching. The source-exhaustion flag in
`ReadDriver` is therefore a plain, worker-owned `bool`. The driver updates
it as it consumes windows on the active parser thread. Consumer-side
checks in `check_for_rows()` and `initial_read()` occur only after
`CSVReadScheduler` has joined. Preserve that ownership and join ordering instead
of exposing the flag to an unsynchronized observer.

Ordinary and bound reads share the background handoff policy. The reader
asks the queue directly whether to wait for more rows. When publication
ends, it joins the current task and rechecks the queue before reporting
a failure or inspecting source exhaustion. The coordinator sleeps between
requests and can parse a window locally or use the speculative pool.
Public row counts advance on consumption. See
[ThreadSafeDeque synchronization](THREADSAFE_DEQUE_DESIGN.md).

Speculative diagnostics have a stronger snapshot requirement. The worker merges
seven cumulative counters after a speculative window, while the consumer may
call `CSVReader::speculative_diagnostics()`. The merge and copy use the same
short critical section so a returned snapshot belongs to one completed merge.
Independent atomic counters would remove individual data races but could still
combine values from different merge epochs and violate cross-counter invariants.

The remaining synchronization is deliberately narrow:

- It makes `speculative_diagnostics()` safe against the reader's own background
  worker. It does not make `CSVReader`, its iterator, row consumption,
  destruction, or mutation generally safe across user threads.
- Source exhaustion and operational parser errors remain worker-owned;
  consumer-side inspection occurs only after the scheduler has joined.
- `utf8_bom()` and `parse_worker_count()` expose state resolved during synchronous
  reader initialization and are not mutated by later worker cycles.
- The diagnostics accessor does not join the worker; it locks only long enough to
  copy or add the fixed set of counters.

Regression coverage lives in `tests/test_threadsafe_deque_race.cpp`
(`[issue_353]`). It observes diagnostics while parsing a 500,000-row,
greater-than-10MB fixture with distinct column values, using separate mmap and
stream `SECTION`s so ThreadSanitizer exercises both source adapters.

### Unicode BOM handling and source offsets

The driver checks the preview once, even for an explicit format. It
rejects UTF-16 and UTF-32 and records a leading UTF-8 BOM for
`CSVReader::utf8_bom()`. The driver advances the view and its absolute
offset together. Delimiter scoring and parsing see the same bytes, so
a second BOM belongs to the first field. Standalone `guess_format()`
checks its own preview before calling the same scoring function.

Each adapter returns a preview of up to 500,000 bytes as the driver's first
`CSVSourceWindow`. Files compare the byte count with the file size. Streams
require EOF during the preview read. The window's `exhausted` flag means all
source bytes are available. Unconsumed records still need decoding before
the driver can signal EOF. A partial stream preview joins the first full
data window. Header parsing can request more input if the selected header
is incomplete. A preview too short to classify a BOM occurs only at EOF.

Offsets always count bytes from the original input.

- A first row after a UTF-8 BOM starts at byte 3. Its `raw_length()`
  excludes those bytes. A BOM-only input produces no rows.
- The driver retains the original preview for diagnostics. A retry
  starts at the first unread byte, including after a long header.
- When a window ends on CR, the next window can begin with LF.
  `CSVParseWindowResult::complete_prefix_length` includes this skipped
  byte. `completed_row()` distinguishes it from an actual row.

Regression coverage lives in `tests/test_read_csv.cpp` (`[read_unicode_bom]`)
for both adapters, guessed/explicit formats, encoding rejection, tiny inputs,
row offsets, and a 600K-row file parsed serially and speculatively. The BOM
variant of `[issue_337]` in `tests/test_edge_cases_large_rows.cpp` covers a
header longer than the mmap head buffer.

### Field storage and conversion contract

`CSVRow` and its iterators carry the width. Each record starts with a
32-bit offset to its optional scalar values, measured from the record
start. A zero marks a lazy row. Next come one more 32-bit offset than
fields and the contiguous decoded text. Adjacent offsets into the text
delimit each field. Equal offsets encode an empty field. Records and
scalars may start at any byte, so access uses fixed-size `memcpy`. The
format is native-endian, private and confined to the current process.

The scanner trims configured whitespace and writes the field once, compacting
doubled quotes directly into the payload. The writer estimates the width
from column names or earlier records. A wider row can grow the offset table,
and a narrower one closes any gap before publication. Normal blocks range
from 4 to 256 KiB. Larger records get larger blocks. Unrepresentable records
yield `RowTooLarge`. A failed speculative fragment can still be discarded
before an error reaches the consumer.

When allocating a text block, the eager `PackedWriter` reserves space for
one scalar per field seen so far, subject to the text size limit. This
avoids copying a large field just to append its scalar. The writer
classifies the final text and appends one `CSVFieldScalar` per field
before publishing the row. If the values do not fit, the writer moves
only the unfinished record to a fresh block.
A reader copies the indexed value into its `CSVField`. Text views and
native bindings bypass these values. A `from_csv_row` factory gets an
ordinary row and can use its cached values through field access.

For width errors the consumer joins the worker before using the queued
record's original offset and length to copy its text from the resident
window. The next physical read waits for the queue to drain. Independent
bound views may retain their source and use a separate lazy quote buffer.
On exception-enabled Windows builds the bound buffer reserves address space
for large slices and commits the used prefix in 256 KiB increments.

### Bounded streaming semantics

Avoid designs that force retaining all parsed chunks globally.

### DataFrame structural edit strategy

`DataFrame` is a row-backed editing facade, not a columnar analytics engine.
Keep normal row access and streaming-friendly storage simple; do not add
columnar indirection to every hot-path field access solely to make structural
edit strategies symmetric.

Current structural edit policy:

- [Row and cell access](https://github.com/vincentlaucsb/csv-parser/blob/master/docs/architecture/paths.md#dataframe-storage)
  uses one acquire load per backend selection inside `DataFrameStorage`.
  Null selects `CleanDataFrame`, which owns physical rows and names. A
  published `DirtyDataFrame` supplies visible names, sparse overlays and
  logical-to-physical mapping. Checked binding validates and maps against
  the same selection. Calls remain direct and inlineable in C++11.
- First-edit promotion: construct all dirty state before release publication and
  retain the clean backing object for readers that captured the previous backend.
  Mutable cells bind to the stable selector. Structural changes and moves are
  exclusive. Moves rebind the dirty backend to its new clean backing before
  publication. Readers never inspect the owning `unique_ptr` or acquire the
  transition lock.
- Read-only column views: `data_frame::RowViewAccessor` reuses `CSVRow`'s decoded,
  trimmed field extraction without constructing a scalar-aware `CSVField`.
  Both backends use it for parsed values; dirty overlays retain their own lookup.
  The [DataFrame column experiments](https://github.com/vincentlaucsb/csv-parser/tree/master/benchmarks/internal/data_frame)
  cover these measurements and the rejected physical-column cache.
- Row insert/erase: mutate `rows` and `keys_` directly and update the handler's
  row bindings and overlay slots because rows are the native storage unit.
- Column insert: delegate validation, schema/key-column remapping, and rebuilding
  to `DirtyDataFrame`, including for a clean input frame. Construct fresh shared
  backing chunks from visible values,
  including sparse edits, without CSV serialization/reparsing. This preserves
  empty fields and zero-column rows and returns the frame to clean handling.
  Stored keys remain stable row identities even after key-column cell edits.
  View keys are retargeted into private owned key-byte storage before their
  parsed backing is released; owning-key types require no additional work.
- Column erase: soft-delete the visible column by removing it from the visible
  column-name list and logical-to-physical column map. Underlying `CSVRow`
  storage is intentionally left unchanged.
- Selection: share immutable parsed rows and independently snapshot editing
  state and visible-column mapping. Row proxies resolve current overlays when
  creating cells; raw underlying rows intentionally exclude logical edits.

This asymmetry is intentional. The consistent principle is to use the cheapest
reliable operation that preserves visible semantics and keeps ordinary row
access simple. If repeated soft deletes leave too much hidden physical storage,
prefer adding an explicit compaction/materialization operation over making all
row access pay for a columnar model.

### CSVRow field iterators produce values

`CSVField` is a short-lived, non-owning text view with a local lazy conversion
cache. Ordinary reads are logically const: only the type and numeric caches
are mutable, so const references can classify and convert without changing text
or interpretation. Custom decimal parsing remains non-const because it changes
interpretation. Forward and reverse field iterators return fields by value.
Navigation does not allocate or construct wrappers; dereferencing creates a wrapper through the
same decoding, trimming and optional eager-scalar path as indexed access.

Each iterator owns its original `RawCSVDataPtr` and captures `data_start`,
`fields_start`, row length and column position. There is no parent-row pointer:
reader reuse, assignment or destruction of the original row cannot redirect the
iterator. Dereference and subscripting decode the packed field and optional
scalar directly from that span. Neither creates another shared owner.
The returned field borrows the bytes. A row or iterator for its chunk
must outlive use of the field or its string views.

An iterator-owned reference is unsafe when a standard adaptor dereferences a
temporary iterator, and a chunk-owned field cache would retain one wrapper per
touched field for the chunk's lifetime and share mutable parsing state. Returning
values avoids both costs. Each dereference has an independent conversion cache;
retain the field value to reuse its parsing results. Arrow access uses a temporary
value-owning proxy without a heap allocation.

The legacy `iterator_category` is `input_iterator_tag`: C++11-17 forward
iterator requirements demand actual references. C++20 `iterator_concept` is
`random_access_iterator_tag`, with value-returning indexing and dereferencing.
The library provides its own small reverse iterator for all supported standards;
C++20 standard reverse iterators and reverse views are also supported. This does
not make the parsed row writable: assigning a field value cannot edit CSV bytes.
See ../../docs/source/row_iterators.md for user-facing examples and migration.

### CSVReader::iterator is single-pass by design

`CSVReader::iterator` carries `std::input_iterator_tag` intentionally — this is a hard architectural constraint, not an oversight:

- Rows are backed by `RawCSVData` chunks that are freed as the iterator advances.
- Promoting to `ForwardIterator` would require retaining every chunk for the lifetime of any copy of the iterator, which means a 50 GB CSV would require 50+ GB of resident memory — defeating the entire streaming architecture.
- Algorithms that require `ForwardIterator` (`std::max_element`, `std::sort`, etc.) may appear to work on small files (where only one chunk is ever allocated) but are unsafe in general: accessing an earlier iterator position after the chunk it pointed into has been freed is undefined behavior.

**Correct pattern when random-access algorithms are needed:**
```cpp
std::vector<csv::CSVRow> rows(reader.begin(), reader.end());
auto it = std::max_element(rows.begin(), rows.end(), cmp);
```

**What NOT to do:**
- Do not add a `std::vector<RawCSVDataPtr>` cache to `CSVReader::iterator` to support multi-pass. That destroys bounded-memory behavior.
- Do not change `iterator_category` to `forward_iterator_tag` without first solving the chunk-lifetime problem.

This invariant is canonical here and summarized in the root `AGENTS.md` guidance.

## 5. Change Impact Map

- Parser state machine changes:
  - parser/core.hpp, speculative/chunks.hpp

- Chunk transition changes:
  - source/mmap.hpp (MmapSource remapping), source/stream.hpp (StreamSource refill)

- Speculative parallel parsing changes:
  - speculative/scanner.hpp, speculative/validator.hpp, speculative/parallel_parser.hpp, parser/window_parser.hpp, speculative/diagnostics.hpp, source/mmap.hpp, source/stream.hpp

- Reader worker/iteration behavior, worker-owned EOF, and concurrent diagnostics
  publication:
  - csv_reader.hpp, csv_reader.cpp, iterator.hpp, parser/scheduler.hpp,
    parser/driver.hpp, parser/window_parser.hpp

- Field extraction, backing storage, and trimming/unescaping:
  - csv_row.hpp, csv_row.cpp, raw_csv_data.hpp, memory/*.hpp

- Parse configuration behavior:
  - csv_format.hpp, csv_format.cpp

- Queue synchronization semantics:
  - thread_safe_deque.hpp, THREADSAFE_DEQUE_DESIGN.md

## 6. Test Guidance by Subsystem

For full testing strategy, checklist, and conventions, see:
- ../../tests/AGENTS.md

## Explicit errors and optional exceptions

- `csv_error.hpp` defines `CSVErrorCode`, `CSVError`, `CSVConversionError`,
  and the reporting helpers for owned and static diagnostic text.
  Reading, DataFrame validation, serialization and writing share this error model.
- `csv_exceptions.hpp` constructs library exceptions and translates failures
  at throwing API boundaries. Delegate to the explicit operation once with
  `checked_call`. It checks the error before returning a result, including
  move-only values. EOF can return false successfully. Void and fluent APIs
  can discard a checked Boolean result. Use `checked_dataframe` for the
  DataFrame lookup and bounds policy. The forward declarations in
  `data_frame/fwd.hpp` require no exception support.
- Field access and conversion call throwing helpers only on failure.
  Physical row bounds retain `std::runtime_error` even through DataFrame
  proxies. Schema bounds in full-row maps use `std::out_of_range`.
- `common.hpp` detects compiler exception support. Throwing API declarations and
  definitions are guarded; explicit-error implementations remain shared by both modes.
  `CSVField::try_get()` and C++23 `as<T>()` use the same typed conversion dispatch,
  including string, view and long-double cases.
- Reader factories create privately initialized readers and return no object on failure;
  no public closed-reader state is introduced. The driver stores read errors.
  For background reads, only the worker writes them. The consumer copies
  them after joining.
  Consumer-side row-policy errors are recorded separately as terminal reader errors.
- Callbacks, schedulers and task pools retain user exception propagation,
  `std::exception_ptr` ownership, cleanup and rethrows. Exception-disabled
  builds call the same callbacks without exception machinery. On Windows,
  the quote arena reports failed reservations and commits locally with
  `std::bad_alloc` when exceptions are enabled.
- DataFrame validation stays in its storage/backend boundary; checked facade and proxy
  operations propagate errors while preserving edit permissions, overlays and key lifetimes.
- `json_converter.hpp` shares object and array traversal. Only objects
  append escaped keys. Full rows visit the visible prefix directly.
  Projections resolve names in request order and preserve duplicates.
  A DataFrame row reads each requested cell once and holds the snapshot
  until formatting finishes. A missing cell fails the whole export.
  A plain CSVRow skips missing fields in a projection.
- Writer checked operations observe stream status and preserve borrowed exception masks.
  File close is explicit when failure must be observed; destructors do best-effort cleanup.
  In both exception modes, `DelimWriter::append_checked_row` validates
  proxies before reading the width. It fetches each field by index and
  keeps it alive until the writer has escaped its text. On the first
  access error the writer drops only the current row's buffered prefix.
  Checked frames write the header first, then share the batch loop with
  C++20 `try_write_rows`. Each drain checks stream status before advancing.
- Errors do not promise rollback of consumed input or emitted output. Allocation and
  resource-failure recovery is outside the explicit-error contract.
