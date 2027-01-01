# Replay a single-threaded CSV read

Open [trace.html](../../docs/assets/trace.html) in a browser or follow
**CSV trace explorer** on the Doxygen home page. It's a single file.
Doxygen copies it beside `index.html` via `HTML_EXTRA_FILES`. An existing
Doxygen HTML page can also use
`<iframe title="CSV trace explorer" src="trace.html" width="100%" height="1200"></iframe>`.

Expand **Calling C++ code** to see how to run the selected example.
The trace binaries use `CSV_ENABLE_THREADS=0`. Select **orchard.csv · CSVRow**
to read all three fields without binding any columns.

**Pack** shows the bytes the writer stored for a row. For `1,A,Plum`,
the first four bytes are zero because the reader classifies values on
demand. Four 32-bit offsets (0, 1, 2, 6) follow. The text starts at
byte 20, so the last field occupies bytes [22, 26). The preview shows
up to 160 bytes per record. **Read** jumps to the first row returned to
the caller. Several rows can enter the queue before that call returns.

The AVX2 CSVRow recording has one handoff at byte 84. The DFA finishes
the window. Choose **orchard.csv · Sparse mapping** to see how reading
one bound row at a time changes the handoffs.

## Compare the replay with a debugger

Start on **Masks** and switch to **Scalar**. The comma at byte 29 in
`"Fig, red"` has raw flag `DELIMITER`. With `quote_escape_` set, the
effective flag is `NOT_SPECIAL`. Step once to see the space at byte 30.
The file offset is the window start (12) plus `data_pos_` (18).
`field_start_` is relative to `row_start_`. The scanner assigns
`field_length_` after the run, so it can stay unchanged for several steps.

**Live state** keeps each variable in place as you step. Gray shows
its last recorded value, even after the parser leaves that scope. A
dash means the variable has no recorded value yet. Mint marks a change
since the previous observation of that variable in the same scope.
Hover for the earlier step. Rewinding or dragging the slider uses only
observations up to that step. Use the **Show** button to scroll to the
current scope. Pointer offsets count bytes from the
base shown in the panel. Expressions such as `used-length` and
`room(next_)` show the field start and remaining storage.

The DFA records one step per ordinary scalar advance. For a quote or
line ending the recorder compares the cursor at dispatch with the next
native stop. Try **Escaped quote** or **CRLF** to see a two-byte advance.
At EOF the DFA may defer the last quote without moving. In that case
`finish_eof()` advances the cursor after pushing the field.

The mint bar shows the operation’s full file range. The grid shows up
to 256 bytes of context and labels partial views. A block load is
lookahead. Picking a boundary, converting a number and committing a field
can refer to bytes already examined. Only the driver counts committed
bytes in **Summary**.

## Find a fallback

1. Open **Summary** for `orchard.csv`. The two recordings read the same
   208 bytes. In the AVX2 recording, BlockParser consumed 127 bytes.
   Another 33 went to the DFA after a rejection. The remaining 48 bytes
   cover the header, the first data row and ordinary DFA work.
2. Select **Byte 84**. The first uncommitted field starts at 84, one
   byte before the rejected block [85, 149). The pink quote in
   `Pe"ach` is at byte 112 in row 10. All three blocks include it.
   The scanner checks the whole block before emitting any fields,
   so even rows 8 and 9 fall back to the DFA.
3. Step forward once. The DFA takes over at 84 and consumes [84, 94).
   Switch to **Scalar** for the same row. That build used the DFA from
   the start. It never rejected a block. **Fallback list** returns to
   the filtered results.
4. Select **Masks**. The comma at byte 29 is inside `"Fig, red"`.
   **Pause** stops at the end of row 2. **Reuse** continues row 3 in
   the same block [21, 85). Step through the number and text in row 3.
   The same field loop handles quoted and unquoted rows. **Decode**
   shows escaped text written into
   storage retained by the binding. Switch files for the complete,
   two-column mapping in `dense.csv`.

On **Publish**, the cursor stays at the row boundary. Mint brackets
above the input show the visible spans that supplied the struct.
A dense read accepts a complete record in one call, so it gets one bracket.
On screens at least 1,280 pixels wide, **Published vector** lists
the values published up to the current step. Rewinding removes later
entries. This replay history copies values from the trace. The native
demo reuses a single struct.

**Native source** highlights the C++ statement behind each event. For
example, **Publish** shows the binding copying staged values into the
caller's destinations. The generator matches statements by source text
and keeps their original line numbers. Gaps omit blank lines and tracing
code. The event's `hook` in the embedded data records where the recorder
observed it. Rebuild after changing C++ so both locations stay current.

Both recordings use the library’s normal serial reader. The SIMD build
can reuse the remaining masks when the next read stays in the same
window. The scalar build uses the DFA throughout. See the
[paired measurements](../../benchmarks/internal/read/resumption.md)
for scanner and struct timings.

## Make a private recording

From the repository root with CMake, Git, Python 3.10+ and a C++20
compiler, run

```sh
python tools/trace/generate.py --check
python tools/trace/generate.py trades.csv --rows --check
python tools/trace/generate.py trades.csv --id quantity --name ticker --delimiter ',' --check
```

Open `build/trace.html`. A user file opens on Summary. **The HTML contains
your data**, including field values and excerpts. Keep it in the ignored
build directory. No browser code reads the original CSV or sends data
over the network. Only regenerate the tracked demo from the bundled files.

The first record supplies column names. Without `--rows`, map a whole integer to `Entry::id`
and text to `Entry::name` (a borrowed `csv::string_view`). Extra columns
are fine. A missing name fails binding, an invalid integer fails conversion
and a change in width stops the read. The last published members survive a
failed conversion. Use `--delimiter '\t'` for TSV and `--quote "'"` for
single quotes. An empty quote disables quoting. These are single-byte
ASCII options. Use `--window 512000` or larger to adjust the source budget.

For a custom binding, edit `Entry` and `try_bind_columns` in
[main.cpp](main.cpp). For example, change the type of `name` to
`std::string` for an owning destination. Adjust the storage labels in
[the viewer](../../docs/assets/trace.html) too. If you change the member
list, update the ordered checksum, publication event in
[recorder.hpp](recorder.hpp) and the views in `inspect()` and `publishedVector()`.
Run the same command to recompile both readers.

## What the recorder measures

The driver accounts for the committed prefix of each window. An
unfinished record can be retried without charging those bytes twice.
Each rejection has its own block range, logical row, physical column
and DFA restart. A retry with no committed bytes contributes a zero
length span. BOM bytes and a skipped LF after a split CR have their own
bucket. The header uses the DFA. A failed conversion can consume a whole
row without publishing it. SIMD skips inside the DFA are attempted work
and can overlap those counts.

Events carry absolute byte offsets. Bit zero is the first byte of a block.
AVX2 covers two 32-byte lanes, SSE2 and NEON cover two 16-byte lanes.
The pink highlight marks the first quote whose placement fails a check
within the recorded block. A check that needs a byte outside the block
can leave the cause unknown. The restart stays at the first uncommitted
field. The excluded punctuation track is derived from recorded quote parity,
quotes and candidates. Missing tracks mean the parser skipped that work
or did not save it. The protected transition loop has no probes.
The recorder observes its flag lookup, field loop and exit points.
A SIMD search can use cached masks or inspect multiple lanes in one
call. Its range shows the pointer advance. The dense reader records
ordinary scalar text byte by byte, integer prefixes and quoted searches
with `std::memchr`. The trace makes no claim about instructions inside
library calls. If a typed read fails, the scanner retries the same input.

The preview holds 64 KiB and each field preview holds up to 160 bytes.
`--cap` defaults to 2,000 events per run and accepts up to 10,000. Counts
continue through EOF or failure. After the cap, indexed rejections still
include the rejecting block and the handoff. A page holds up to 256
rejections. Copy the adjacent page command below the list to retrace
with the same options and a verified SHA-256 of the original file. Page
numbers start at zero. Use the same checkout, machine and compiler.
The two-event view cannot show field events omitted from the recording.

## Rebuild and test

```sh
python tools/trace/generate.py --check --output docs/assets/trace.html
python tools/trace/check.py
doxygen Doxyfile
node javascript/tests/trace.mjs
```

The browser check uses the JavaScript package's Playwright and Chromium.
Run `npm ci --ignore-scripts` and `npx playwright install chromium`
in `javascript/` if needed. The documentation workflow runs both checks.
Use `--no-build` only when the executables still match the source tree.

`CSV_BUILD_TRACE_EXPLORER` defaults off. The generator builds private
`csv_trace` executables with threads disabled, one with the compiler's
SIMD backend, one with `CSV_NO_SIMD=ON`. Only the private recorder gets
the forced include. `--check` compares the ordered result digest,
row count and first 160 error bytes with uninstrumented `csv` in each
build. A missing SIMD backend stops the build.

The scalar option disables the parser's vector search, quote decoder
and bound string SIMD. GCC and Clang disable automatic vectorization
in the recorder. MSVC uses `/Od` for the scalar recording. Integer
conversion uses classify_scalar. This example has no floating-point
member. The separately configured fast_float backend has its own
SIMD guards. No claim applies to machine instructions in external
libraries, the standard library or the compiler runtime.
