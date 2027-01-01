# Journey of a CSV Field {#csv_field_journey}

This document follows one field from source bytes to user-facing `CSVField`.
It is intentionally a narrative debugging guide, not a component inventory.
Use it when a parsed value is wrong and you need to know where the bytes could
have changed shape.

## The Short Version

Ordinary rows own decoded bytes. Bound reads can skip unselected fields.

1. A source adapter (`MmapSource` or `StreamSource`) provides a byte window.
2. The driver checks the preview for a BOM before resolving the format.
   It skips one UTF-8 BOM and rejects UTF-16 and UTF-32. `WindowParser`
   chooses serial or speculative parallel parsing for each window.
3. The scanner reports field boundaries to the row output policy.
4. The writer copies trimmed values into the payload and decodes quote pairs.
5. A `CSVRow` retains the block containing the completed record.
6. Field access borrows a byte range. Classification is lazy by default.

Speculative parsing changes how rows become safe to release. It does not change
the public `CSVRow` / `CSVField` ownership model.

The source adapters live in `include/internal/source/` and
`csv::internals`. The speculative-only helpers live in
`include/internal/speculative/` and `csv::internals::speculative`.

## Source Bytes Enter the Parser

There are two source paths:

- `MmapSource`
  - Used by the filename constructor on native builds.
  - Maps source windows at the offsets requested by the driver.
  - Keeps a mapping available while scanning and diagnosing queued rows.

- `StreamSource`
  - Used by `std::istream` constructors and by the filename constructor on
    Emscripten.
  - Reads bytes into owned buffers, carrying incomplete trailing records
    into the next window.

Both paths feed byte windows into the same window parser. Bugs may
still exist in only one path because source ownership, window construction, and
remainder handling are different.

## Runtime Scheduling

`CSVReader` does not parse bytes directly. It asks `CSVReadScheduler` to run a
read cycle.

- A complete preview with one parser worker keeps both ordinary and
  bound reads on the caller. The driver still decodes unread records.
- Other threaded reads use a background coordinator that transfers
  exceptions back to the consumer thread.
- With `CSVFormat::threading(false)`, the scheduler runs the same read work
  synchronously on the caller thread.
- With `CSV_ENABLE_THREADS=0`, the scheduler is always synchronous.

Runtime threading opt-out also disables speculative parallel parsing for that
reader. The row and field ownership model is otherwise unchanged.

## Serial Path

Serial parsing is the simplest path:

```text
CSVReader
  -> CSVReadScheduler
  -> ReadDriver::next() requests a window from MmapSource or StreamSource
  -> WindowParser::parse_rows()
  -> CSVParserCore::parse_chunk(chunk, window.owner, parser.output(), options)
  -> RowCollection
  -> CSVReader::read_row() / read_chunk() / iterator
  -> CSVRow
  -> CSVField
```

`CSVParserCore` owns the DFA state for this path. It handles:

- delimiter detection
- quote state
- escaped quote pairs
- CR, LF, and CRLF row endings
- field boundary recording
- row emission

For example, the record `a,,"b""c"` has width three. Its offset table is
`[0, 1, 1, 4]` and its payload is `ab"c`. Index one is empty. Index two
covers three bytes starting at payload offset one. The scanner already
knows the source span, so the row can report its original byte length
even though decoding removed punctuation.

## Speculative Parallel Path

Speculative parsing is used only when threading is compiled in, runtime
threading is enabled, speculative parsing is requested, and the source is large
enough.

The high-level flow is:

```text
MmapSource / StreamSource window
  -> make_speculative_parse_chunks()
  -> SpeculativeScanner
  -> ParallelCSVParser worker parsers
  -> SpeculativeParseValidator
  -> RowCollection
  -> CSVReader consumer APIs
```

The key idea is that worker chunks need a guessed initial DFA state. The
speculator asks one question:

> Does this chunk probably start inside a quoted field?

The scanner uses lightweight quote/newline evidence and ambiguity heuristics to
choose an initial `ParserDFAState`. Each worker passes that state and the
slice's source offset in `ParserChunkOptions` and writes to its own sink.

The validator is the safety gate. It releases rows only after checking that the
previous chunk's ending state matches the next chunk's expected starting state.
If speculation was wrong, the validator repairs by reparsing the affected bytes
with the correct state.

After validation, rows are ordinary `CSVRow` objects. Consumer-side field access
does not know whether the row came from serial parsing or speculative parsing.

Low-level flow:

```text
source window bytes (driver already checked the preview for a BOM)
  |
  v
make_speculative_parse_chunks()
  |
  +--> chunk 0 bytes + owner + offset + sequence_number
  |       |
  |       +--> starts_at_record_boundary = true
  |       +--> assumed_start_state = outside quotes
  |
  +--> chunk N bytes + owner + offset + sequence_number
          |
          v
      SpeculativeScanner::speculate()
          |
          +--> quote/newline prefix scan
          +--> q-o / o-q evidence
          +--> ambiguity counters
          +--> optional probability / size heuristic
          |
          v
      SpeculativeParseChunk
          |
          +--> bytes
          +--> owner
          +--> offset
          +--> sequence_number
          +--> assumed_start_state
          +--> starts_at_record_boundary

ParallelCSVParser::parse_chunks()
  |
  +--> worker parser 0
  |       |
  |       v
  |   CSVParserCore::parse_chunk(bytes, owner, records, options)
  |       |
  |       v
  |   split_parsed_chunk_rows()
  |       |
  |       +--> prefix_fragment
  |       +--> complete_rows
  |       +--> suffix_fragment
  |       +--> ending_state
  |
  +--> worker parser 1 ... worker parser N
          |
          v
      ParsedChunkRows

SpeculativeParseValidator
  |
  +--> expected_start_state matches parsed initial state?
  |       |
  |       +--> yes:
  |       |      - join pending suffix with prefix fragment if needed
  |       |      - release complete_rows in sequence order
  |       |      - save suffix_fragment for next chunk
  |       |
  |       +--> no:
  |              - concatenate affected bytes/fragments
  |              - reparse with correct ParserDFAState
  |              - release repaired rows
  |              - increment repair diagnostics
  |
  v
RowCollection::append_rows()
  |
  v
CSVReader consumer APIs
```

Important ownership detail: each speculative chunk carries an `owner` shared
pointer for the bytes it parsed. When the validator repairs by concatenating
fragments, the repaired bytes receive their own owner. Either way, released
`CSVRow` objects retain only their decoded output blocks and shared metadata.

## Split Rows and Fragments

Chunk boundaries can split a CSV record. This is especially common when quoted
fields contain embedded newlines.

Speculative parsing represents edge pieces explicitly:

- `prefix_fragment`
  - A leading partial record that belongs to a previous chunk.
- `complete_rows`
  - Rows that are complete inside this chunk.
- `suffix_fragment`
  - A trailing partial record that must be joined with a later chunk.

The validator owns fragment stitching. That is where split rows become complete
rows before being released to `RowCollection`.

Serial parsing handles the same semantic problem through remainder/backtracking:

- `MmapSource` maps from the first unread byte.
- `StreamSource` stores leftover bytes and prepends them to the next read.

## Row Queue Handoff

The reader chooses the queue when it connects its parser to the source.
Synchronous readers use `SingleThreadDeque<CSVRow>` both with
`CSVFormat::threading(false)` and with `CSV_ENABLE_THREADS=0`.
A background coordinator uses `ThreadSafeDeque<CSVRow>` even when only one
parser worker runs. Speculative workers continue to hand off ordered vectors.
The consumer detaches a vector into its local queue and advances the same
cursor as a synchronous reader.

Both queues satisfy the parser queue concept: push rows, append row batches, pop
rows, drain rows, and expose wait/notify hooks. Diagnostic helpers such as
`ThreadSafeDeque::inspect()` are intentionally not part of the shared queue
contract.

## From CSVRow to CSVField

A `CSVRow` shares ownership of a block. The two offsets for a field
locate its decoded text even when it contains NUL bytes. A `CSVField`
borrows that text and caches its own conversions. A field iterator retains
the block, so it still works after reassignment of the original row.

## Where Copies Happen

- A stream fills an input buffer. The file path maps a window.
- Both paths write ordinary fields into a packed payload. Only an unfinished
  record may need relocation when its width or size exceeds an estimate.
- Repair may concatenate split source fragments.
- Copying a row shares a block. Getting a string view borrows its bytes.
  Asking for `std::string` copies them.
- Bound string views can borrow input directly or retain a separate buffer
  for escaped fields. They have a different lifetime contract.

## Common Bug Sites

Check these first when field data looks wrong:

- Mmap vs stream path parity.
- Chunk boundaries around fields larger than 10MB.
- CRLF split across chunks.
- Embedded newlines inside quoted fields.
- Wrong speculative initial quote state.
- Validator repair path and fragment concatenation.
- `RawCSVData` backing ownership lifetime.
- Quote compaction and payload offsets in the packed writer.
- Trim behavior at field materialization.
- Lazy scalar classification/conversion behavior in `CSVField`.
- Runtime `CSVFormat::threading(false)` path, which should change scheduling
  only, not row contents.

## Debugging Rule of Thumb

If the field boundary is wrong, start in `CSVParserCore` or the speculative
fragment/validator path.

If the boundary is right but the string value is wrong, start in `CSVRow`,
`CSVField`, or `RawCSVData` ownership/materialization.

If only large files fail, suspect chunk boundaries.

If only one constructor fails, suspect `MmapSource` or `StreamSource`.
