# Read paths for v5.12.1

`csv::Document` provides indexed access to files.
Ordinary, bound and borrowed callback reads share the scanner. Parallel
callbacks use compact batches below a 2 GiB input budget and packed rows
for larger budgets. The driver checks the preview once before reading the header.

## Public dispatch

```mermaid
flowchart LR
  F[Native file] --> M[MmapSource]
  S1[Stream, borrowed text or Emscripten file] --> S2[StreamSource]
  M --> D[ReadDriver checks BOM and resolves format]
  S2 --> D
  D --> P[WindowParser reads requested header]
  P --> R[CSVReader]
  click M "../../include/internal/source/mmap.hpp"
  click S2 "../../include/internal/source/stream.hpp"
  click P "../../include/internal/parser/window_parser.hpp"
  R --> O[Ordinary rows]
  R --> N[Bound reads]
  R --> V[CSVReader::for_each_row]
  V --> T{Pending input}
  T -->|lookahead or packed rows| H[Borrow buffered rows first]
  T -->|bound queue| U[Restore first unread offset]
  T -->|saved callback queue| A[Drain compact batches]
  T -->|none| W{Execution path}
  H --> W
  U --> W
  A --> W
  W -->|one effective worker| S[DirectOutput]
  W -->|multiple workers and budget below 2 GiB| C[CallbackOutput]
  W -->|multiple workers and larger budget| O
  click D "../../include/internal/parser/driver.cpp"
  click R "../../include/internal/csv_reader.hpp"
  click V "../../include/internal/csv_callback.hpp"
```

## Scanning and classification

```mermaid
flowchart LR
  I[Source window] --> B[WindowParser handles split CRLF]
  B -->|whole chunk| U[parse_chunk with sink and ParserChunkOptions]
  B -->|bounded reads| H[parse_prefix or resume_prefix]
  U --> C[CSVScanner DFA]
  H --> C
  C -->|eligible after first record| Lanes[Load two SIMD vectors]
  Lanes --> X[simd::BlockParser]
  X -->|ordinary text or quoted span without a quote| Lanes
  X -->|complete fields| P
  X -->|tail or uncertain quoting| C
  click X "../../include/internal/simd/blocks.hpp"
  C -->|available backend| M[SIMD structural masks]
  C -->|scalar or tail| L[Byte search]
  M --> C
  L --> C
  C --> P[Compile-time output policy]
  click C "../../include/internal/parser/core.hpp"
  click M "../../include/internal/simd/scan.hpp"
```

With SIMD enabled, unbounded scans and serial bound reads without
trimming use the resolved delimiter and quote for both paths. Commas,
tabs, pipes and semicolons follow the same rules. The DFA resolves pending state and completes the
first record of the slice. The SIMD parser then scans two native vectors
at a time, 64 bytes on AVX2 and 32 on SSE2 and NEON. Bit zero describes
the first byte. The selected backend determines the mask width.

Inside a quoted field the parser searches for quotes first. When neither
vector contains one, it skips both, including any embedded separators.
Outside quotes it skips ordinary text unless a possible closing quote
requires validation. Shift-XOR parity masks embedded separators. Quote
placement and doubled-quote state carry across vectors. With quoting
disabled every separator counts and quotes remain ordinary text.

The parser extracts CR and LF masks only when a field ends. A mask can
hold several records or part of one. The parser folds CRLF into one
ending and checks one byte ahead if CR occupies the last position. At
the end of an input window the scanner reports the pending LF check
in its result. `WindowParser` skips one leading LF in the next window
and adjusts the source offset. Each speculative slice supplies its own
starting state and offset. Only record endings publish a row.

All three backends call the same compile-time output policy as the DFA
directly. The parser returns the first uncommitted field, current row
offset, field count and pending LF state. The DFA resumes on ambiguous
quotes or a short tail. Headers and bounded reads cannot batch ahead.
Trimming requires the DFA to locate the field edges. Both scanner paths
use the internal `CSV_SIMD_ENABLED` value derived from the selected backend.
`CSV_NO_SIMD` selects scalar parsing throughout.

## Field materialization and ownership

```mermaid
flowchart LR
  P[CSVRowOutput] -->|compile-time classification policy| W[PackedWriter]
  W --> H[Scalar offset and cumulative field offsets]
  H --> D[Decoded text]
  D -->|eager| S[Scalar values]
  D -->|lazy| A[Complete record in RawCSVData]
  S --> A
  R[CSVRow with width] -->|shared ownership| A
  R -->|capture once| T[Field iterator]
  T -->|shared ownership| A
  T -->|index in captured span| F[CSVField value]
  R -->|indexed access| F
  R --> M[DataFrame column]
  M -->|bind on each dereference| K[Cached read-only cell]
  O[Editing overlay] -->|copy edited text under lock| K
  click T "../../include/internal/iterator.hpp"
  click F "../../include/internal/csv_row.cpp"
  click K "../../include/internal/data_frame/data_frame_cell.hpp"
  V[Parallel CSVRowView] -->|large budget fallback| R
  V -->|borrows descriptors| B[CallbackBatch]
  B --> I[Shared input slice or repaired seam]
  B --> E[Decoded escape storage on first use]
  click W "../../include/internal/parser/driver.hpp"
  click B "../../include/internal/parser/callback_batch.hpp"
  click W "../../include/internal/raw_csv_data.hpp"
  click V "../../include/internal/csv_row.hpp"
```

Adjacent offsets delimit a field. The first word locates the scalar values
within the same record, or is zero for a lazy row. Only an unfinished
record can move. Owning rows retain their block independently of input
windows. Callback views and their field spans expire on callback return.

## DataFrame storage

The row-backed DataFrame uses the same selector for checked and throwing
access. Each selection reads the published pointer once. Checked cell
binding uses that selection for both bounds checks and column mapping.

```mermaid
flowchart LR
  P[Row or column proxy] --> S{Acquire dirty pointer}
  S -->|null| C[Clean backing]
  S -->|published| D[Dirty schema and column map]
  D -->|edited| E[Row overlay]
  D -->|unedited| C
  C --> R[Physical CSVRow fields]
  J[JSON selection] --> P
  R --> V[Checked cell]
  E --> V
  V --> F[Format while the cell owns the snapshot]
  click F "../../include/internal/json_converter.hpp"
  W[First edit] --> L[Lock and recheck owner]
  L -->|absent| A[Build schema and all row slots]
  A -->|release publication| D
  L -->|already published| D
  D -->|exclusive column rebuild succeeds| M[Replace rows and publish null]
  M --> C
  click S "../../include/internal/data_frame/data_frame_storage.hpp"
  click C "../../include/internal/data_frame/clean_data_frame.hpp"
  click D "../../include/internal/data_frame/dirty_data_frame.hpp"
  click E "../../include/internal/data_frame/row_overlay.hpp"
```

Readers that saw null can finish against the stable backing during the
first edit. Mutable cells resolve their edit destination through storage.
Selection snapshots edits independently. Structural changes and moves
require exclusive access. A move rebinds the dirty backend before publishing
it in the destination. A failed rebuild leaves the current backend in place.

### Indexed documents

The optional `csv_indexed` target provides `Document`. At compile time
the frame selects its indexed provider. Positional access shares the
resident frame's checked interface. Keyed operations and the resident
clean-to-dirty transition remain specific to the default specialization.

```mermaid
flowchart LR
  A[Document] -->|row or page| P[Advance to requested prefix]
  A -->|exact count or insert or erase column| F[Finish source index]
  P --> I[IndexedCSV record order]
  F --> I
  I -->|source row| C[Bounded page cache]
  I -->|inserted row| R[Owned row]
  C --> S[Apply sparse edits]
  R --> S
  S -->|unchanged layout| V[Row snapshot]
  S -->|changed layout| L[Project visible columns and defaults]
  L --> V
  A -->|save| B[Finish index and select layout]
  B -->|unchanged| X[Copy clean ranges and encode edits]
  B -->|changed| Y[Write projected pages]
  click A "../../extras/csv_document.hpp"
  click I "../../extras/document/csv_indexed.cpp"
  click C "../../extras/document/paging.cpp"
  click L "../../extras/document/csv_document.cpp"
  click B "../../extras/document/save.cpp"
```

The caller serializes access and keeps the source stable. Scanning can
read ahead of the indexed prefix. Page reads pass the first record's
source offset to `parse_chunk`. When the last record moves earlier, the
save path checks the returned quote state before flushing the tail.
An open quote would otherwise swallow the following rows.

A row or cell can retain parsed data after page eviction. Structural
edits and moves invalidate proxies.
Projection records each row's original offset even when rows are reordered
within one arena. Save observers run synchronously on the caller's thread.
Only a successful `write_and_open` returns a new, clean document.

## Scheduling and speculation

```mermaid
flowchart LR
  Q[Caller needs rows] --> H{Background handoff}
  H -->|no coordinator| L[Local scanner]
  H -->|shared queue| D[Coordinator requests one window]
  D --> E{Eligible for splitting}
  E -->|multiple workers and slices| S[Split and speculate]
  E -->|otherwise| L
  S --> W[Indexed workers]
  W -->|consecutive ready slices| V[Validate in source order]
  V -->|wrong initial state| R[Repair slice]
  R --> J[Join fragments]
  V --> J
  J --> O[Publish through shared deque]
  L -->|background| O
  L -->|synchronous rows| F[Local FIFO]
  O -->|packed or bound chunks| T[Detach vector or gather singletons]
  T --> F
  F --> C[Caller drains]
  O -->|single pop or on-demand callback| C
  O -->|callback prefetch| K[Join current window]
  K --> C
  C -->|on demand| Q
  K -->|prefetch one more window| D
  click H "../../include/internal/parser/driver.cpp"
  click D "../../include/internal/parser/scheduler.hpp"
  click E "../../include/internal/parser/window_parser.hpp"
  click S "../../include/internal/speculative/scanner.hpp"
  click W "../../include/internal/speculative/parallel_parser.hpp"
  click V "../../include/internal/speculative/validator.hpp"
  click O "../../include/internal/thread_safe_deque.hpp"
  click T "../../include/internal/reader_queue.hpp"
  click K "../../include/internal/csv_callback.hpp"
```

The driver resolves background handoff independently of splitting. A
threadless build, runtime opt-out or complete preview with one worker
keeps reads on the caller without allocating a coordinator. Otherwise the
reader allocates one coordinator and starts its thread on first demand.
Readers ask the queue whether to wait. After publication ends they join
the task and drain remaining rows before reporting a worker failure.

The window parser resolves the worker count once. Disabled threading and
known sources below the size threshold use one worker. For streams of
unknown length, the bytes seen so far must reach the threshold before a
window can split. One-worker reads and windows that fit in one slice
stay local, including a short final window.

For eligible windows the splitter divides the larger of the requested
byte count and the resident input size by the worker count, rounding up.
It caps each slice at 5,000,000 bytes (`CSV_CHUNK_SIZE_DEFAULT / 2`).
Two workers can therefore parse a 20 MB window in four slices. The
source budget still determines how much input can back a single record.

For each slice, the scanner checks quote boundaries and record counts
before estimating the odds of starting inside a quote. Near ties use the
shorter maximum record length. The first slice always begins at a known
record boundary. The validator repairs any incorrect guess before release.

For packed rows, bound records and compact callback batches, the
[task pool](../../include/internal/parallel/indexed_task_pool.hpp) keeps
one readiness byte per slice. Workers mark completed slices under the
pool mutex. The coordinator takes each contiguous prefix in source order
and unlocks before validation, seam repair and queue handoff. Later
slices can still be running. Out-of-order results stay in their original
slots until the preceding slices are ready. Compact batches skip a
discarded speculative row by advancing their starting index. The pool
drains workers before returning or propagating an exception.

## Native binding

For direct record reads and serialization the selection happens at
compile time. An explicit `bind_record` selects reflected members directly.

```mermaid
flowchart LR
  T[Record type] --> F{Factory for this operation?}
  F -->|from_csv_row| O[Consume one accepted CSVRow]
  O --> R[Construct on the caller thread]
  R -->|More records requested| O
  F -->|to_csv_fields| W[Writer]
  F -->|no| C{Explicit record_traits?}
  C -->|yes| D[Declared columns]
  C -->|no, eligible C++26 type| M[Reflected members]
  D --> B[Reader mapping]
  M --> B
  D -->|Data fields in binding order| W
  D -->|Header requested| H{All selectors named?}
  H -->|Yes| W
  H -->|No| E[InvalidArgument before buffering]
  M -->|Direct values or static names| W
  click C "../../include/internal/reflection/traits.hpp"
  click M "../../include/internal/reflection/metadata.hpp"
  click D "../../include/internal/reflection/visitation.hpp"
  click O "../../include/internal/csv_reader.hpp"
```

```mermaid
flowchart LR
  B[Bound columns or records] --> H[Consume buffered rows first]
  H -->|serial| D{Dense plan and eligible input}
  H -->|parallel| S[Bound chunk parser]
  S --> F[Scanner establishes first boundary]
  F --> D
  D -->|mapped scalars| T[Typed conversion]
  D -->|strings| M[Reuse masks or search for closing quote]
  M -->|safe span or owning decode| T
  M -->|needs backing storage or more input| G
  D -->|no or incomplete| G[Bound scanner with field readers]
  T --> O[Staged typed output]
  G --> O
  click B "../../include/internal/csv_reader.hpp"
  click S "../../include/internal/speculative/parallel_parser.hpp"
```

Dense conversion depends on the column plan, sentinels and each record.
Sparse mappings keep field readers. An already buffered row uses its own
conversion path. Parallel plans use the existing splitter and validator.

String plans cache masks relative to a contiguous window. Numeric-only
cursors omit the cache. Safe dense reads bypass the general scanner.
Quoted fields use the pending-quote decision and doubled-quote decoder.
Escaped views fall back to `BoundOutput`. It lazily attaches a
[quote arena](../../include/internal/memory/quote_arena.hpp) to the
source slice so both decoded and borrowed bytes stay valid across failed
reads and EOF. A successful read can replace the previous owner. By
contrast, serial `DirectOutput` can reuse its decode buffer as soon as
the callback returns.

Guarded capacity estimates use the file preview or splitter sample and
leave small inputs on normal growth.

### Serial resumption

The [trace recorder](../../tools/trace/README.md) shows how serial
bindings reuse a block across calls to `try_read_row`.

```mermaid
flowchart LR
  R[try_read_row with a binding] --> B{Buffered row}
  B -->|yes| C[convert_ordinary]
  B -->|no| D{Dense plan}
  D -->|yes| T[next_typed]
  D -->|no| N[next_bound]
  T -->|incomplete| N
  N --> W{Same retained window}
  W -->|no| P[parse_prefix with DFA]
  W -->|yes| S[resume_prefix]
  S -->|scalar or trimming| A[DFA]
  S -->|SIMD without trimming| X[Restore masks or load a block]
  X -->|tail or rejection| A
  X -->|complete fields| H[BoundOutput]
  A --> H
  P --> H
  H --> F[BoundOutput end_row]
  F --> V[Check width and conversion]
  C --> J[Commit or report error]
  T -->|complete| J
  V --> J
  click S "../../include/internal/parser/core.hpp"
  click N "../../include/internal/parser/driver.cpp"
  click X "../../include/internal/simd/blocks.hpp"
```

The driver clears resume eligibility on consumption, repositioning and
before calling the sink. Only a successful read with a retained suffix
restores it. A new chunk clears the cursor in BoundOutput. The cursor
holds offsets and fixed-width masks. A different SIMD width causes a
fresh scan at the next row boundary. Quote state belongs to the end
of the classified block. The scanner owns the next logical row. Only
the latter advances on a pause. Scalar conversion can advance staging
slots independently. After a rejection the DFA starts at the first
uncommitted field. The next record may try blocks again.

The scanner calls BlockParser in one place. Both modes walk the same
separator bits and send fields through the same output policy. A bounded
scan counts the first DFA record against its budget. When the last
requested record ends inside a block, the scanner saves the unused
masks. An unlimited scan compiles out the budget check.

The DFA has its own single-lane cache in CSVScanner. Dense string
conversion uses BoundStringScan within one read_record call. Neither
shares the bound cursor. Stoppable callbacks can resume within
one visitor, but use DirectOutput and keep the DFA. The JavaScript
bridge calls parse_prefix on a fresh batch and compacts bytes in place.
Neither caller saves block masks. Parallel validation and unbounded parse_chunk
keep the existing block traversal.

## Serial callback execution

```mermaid
flowchart LR
  R[Reader cursor] --> W[Resident or new window]
  W --> U{Callback result type}
  U -->|void| C[parse_chunk and eligible simd::BlockParser]
  U -->|bool or CSVError| P[parse_prefix for one row]
  P --> D[DirectOutput]
  C --> D
  D -->|continue bounded scan| N[resume_prefix]
  N --> D
  D -->|false| S[Consume only completed prefix]
  D -->|window complete| R
  S --> R
  click W "../../include/internal/parser/driver.cpp"
  click D "../../include/internal/csv_callback.hpp"
  click N "../../include/internal/parser/core.hpp"
```

A final input window can still contain unread rows. On a successful stop
the driver keeps its suffix even when the source is exhausted. The
window parser handles split CRLF. Continuation needs neither a seek
nor a saved scanner. Each invocation creates a fresh visitor.

## Parallel callback execution

```mermaid
flowchart LR
  Q[Reader queue] -->|pending rows first| D[Caller drains validated batches]
  Q -->|needs input| S[Existing coordinator]
  S --> W{next_staged_window splits input?}
  W -->|yes| V[Validate ready prefixes and repair seams]
  W -->|no| L[Local compact scan]
  L --> B[CallbackBatch with input owner and decoded bytes]
  V --> B
  B -->|on demand| D
  B -->|eligible void callback| H[Join current window]
  H --> D
  H -->|more input| P[Prefetch at most one more window]
  P --> W
  D -->|false| J[Join producer and retain unread suffix]
  J -->|another callback| Q
  J -->|ordinary or bound read| O[Restore first unread offset in resident bytes]
  click S "../../include/internal/parser/scheduler.hpp"
  click W "../../include/internal/parser/driver.hpp"
  click B "../../include/internal/parser/callback_batch.hpp"
  click H "../../include/internal/csv_callback.hpp"
  click O "../../include/internal/csv_reader.cpp"
```

Bound reads and compact callbacks share `next_staged_window`. A local
scan finishes the last row at EOF and appends its payload directly.
Only split windows use the pool. Bound reads pass the conversion plan
and collect staged records. Callbacks pass column names and collect
spans for delivery on the caller thread.

## Callback delivery

```mermaid
flowchart LR
  S[DirectOutput] -->|ordinary text| I[Input spans]
  S -->|doubled quotes| T[Reusable decode scratch]
  T --> A[Reusable field views]
  I --> A
  B[Compact queue] --> F[Offset and length spans]
  F --> V
  P[Packed queue] --> D[Detach vector]
  D --> R[Borrow CSVRow]
  A --> V[CSVRowView]
  R --> V
  V --> C[Ordered caller callback]
  click S "../../include/internal/csv_callback.hpp"
  click D "../../include/internal/thread_safe_deque.hpp"
```

Serial callbacks start with 16 inline field views and can grow. Stoppable
serial callbacks scan bounded prefixes. Parallel compact batches store four
32-bit values per row and two per field. The high offset bit selects decoded
storage. Absolute source offsets use the slice base. On-demand callbacks
can consume validated prefixes while workers finish the current window.
For void callbacks on files larger than the configured budget,
`RowVisitor::pipeline` joins the current window before draining its
queue. It can overlap delivery with production of one additional window.
Streams and callbacks returning `bool` or `CSVError` request work on
demand. All callbacks run on the caller in source order.
Cancellation and exceptions join the coordinator before destroying queues.

## Traversal state and lifetime

```mermaid
flowchart LR
  R[CSVReader] --> I[Driver and input window]
  R --> Q[Active queue slot]
  Q -->|binding plan present| B[Bound staging queue]
  Q -->|no plan| C[CallbackQueue]
  C --> M[Partial batch and next index]
  C --> V[Remaining validated batches]
  R --> L[Ordinary row FIFO and detached suffix]
  A[Invocation only] --> F[Callback reference and row scratch]
  F --> T[CSVRowView expires on return]
  click R "../../include/internal/csv_reader.hpp"
  click C "../../include/internal/parser/callback_batch.hpp"
```

`false` consumes the current row. The reader counts accepted deliveries
in `n_rows()` and tracks physical records separately, including ignored
widths. The callback queue uses the existing type-erased slot. Each
invocation may use a different callable. A mode switch can parse unread
bytes again, without replaying delivered rows. A packed stop leaves the
unread part of the detached batch in the ordinary FIFO. Application and
reader errors are sticky. Callback exceptions propagate after marking the
reader failed. Reentrant consumption is unsupported.

## Checked writing

```mermaid
flowchart LR
  F[try_write_frame] -->|resident| H[Write visible header]
  F -->|provider| N[Resolve exact count and schema]
  N -->|success| H
  N -->|failure| U[Return before header]
  H --> B[Batch loop]
  R[try_write_rows in C++20] --> B
  B -->|checked row| I[Validate proxy and read width]
  S[try_write_row with checked fields] --> I
  B -->|other rows| O[Ordinary row writer]
  I --> T[try_field by index]
  T -->|success| E[Escape while field is alive]
  E -->|more fields| T
  T -->|error| X[Discard current row and return error]
  I -->|zero fields| D[End record]
  E -->|last field| D
  click T "../../include/internal/csv_writer.hpp"
```

## Optimization coverage

File and stream sources supply windows to the same `ReadDriver`.
Source dispatch happens on preview and refill. The driver skips a
leading UTF-8 BOM before scoring delimiters, even if no header is read.
With an explicit dialect, parsing starts at the same adjusted offset.

| Workflow after headers | Output | Block scan on eligible SIMD input | Scheduling |
|---|---|---|---|
| Synchronous CSVReader | Packed rows with optional trailing scalar values | Unbounded scans | Caller, local FIFO |
| Background CSVReader | Packed rows with optional trailing scalar values | Unbounded scans | One slice stays local and appends singletons to the shared queue. Multiple slices release ordered batches. Chunk reads detach vectors or gather leading singletons into the local FIFO. |
| Forward and reverse field iteration | Field value borrowing the iterator's retained block | Already scanned | Caller |
| DataFrame column iteration | One refreshed cell snapshot per dereference | Already scanned | Caller, overlay lock for edited rows |
| Buffered rows before callback dispatch | Borrow existing packed rows | Already scanned | Caller |
| Serial void callback | Direct views | Unbounded scans | Caller |
| Serial bool or CSVError callback | Direct views | Bounded DFA only | Caller |
| Parallel void callback below 2 GiB | Compact spans | Unbounded scans | Local or ordered prefixes. File prefetch joins a window before delivery. |
| Parallel bool or CSVError callback below 2 GiB | Compact spans | Unbounded scans | Local or ordered prefixes, on demand |
| Parallel callback at least 2 GiB | Packed rows | Unbounded scans | Reader fallback |
| Read factory | Ordinary row passed to factory | Ordinary row path | The caller finishes each record before checking the next row. A failure preserves earlier results in the batch. |
| Dense native record | Typed fields | Bypassed on success | Caller or background staging, ordered prefixes for multiple slices |
| Serial bound resume | BoundOutput, same window | Same field loop as unbounded reads, saved masks at the row limit, DFA on startup, trim, tails or rejection | Caller |
| Background bound scanner fallback | Field readers | Unbounded slices | Background staging, ordered prefixes for multiple slices |
| DataFrame JSON | One checked cell per requested position, including duplicates | Already scanned | Caller, snapshot retained through formatting |
| DataFrame clean access | Physical row fields | Already scanned | Caller, no transition lock |
| DataFrame edited or mapped access | Overlay or mapped physical field | Already scanned | Caller, synchronized overlay access |
| Document page or row | Indexed snapshot with sparse edits and optional projection | Unbounded scan within the selected page | Caller, serialized access |
| Document save | Copy clean byte ranges or stream projected pages | Finish indexing, reindex projected output on reopen | Caller, synchronous progress |
| Document writer export | Header and visible fields with padded short rows | Resolve complete schema before export | Caller, bounded page cache |
| Checked rows and frames | Escaped bytes from indexed fields | None | Caller |
| Mapped record header | Escaped names after validating all selectors | None | Caller |
| Writer data rows | Escaped bytes | None | Caller |

[Serialization](../../include/internal/csv_writer.hpp) buffers a range
until record-boundary drains or the final flush. DataFrame output visits
visible cells directly, and string fields avoid temporary copies. The
ordinary writer retains its auto-flush setting. The public callback
lifetime and order are unchanged. The view layout has changed since
the first beta snapshot, so rebuild consumers together.
