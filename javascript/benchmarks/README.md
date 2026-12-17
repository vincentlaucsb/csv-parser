# CSV parsing benchmarks

## Dynamic typing

### In-memory strings

Run `npm run benchmark:strings` from `javascript/` after building and
installing Playwright Chromium. The [string measurements](strings.json)
use the same four 500,000-row inputs as the file comparisons. The runner
decodes each file once before timing and calls both synchronous parsers
with the same JavaScript string. Quail's UTF-8 encoding and construction
of JavaScript rows are included. The timer excludes I/O, worker startup
and result verification.

Compare **Quail off** with **Papa off** for string output. **Native** and
**Compat** are Quail's native and Papa-compatible typing modes. Compare
both with **Papa on**. Times are median milliseconds. Lower is faster.

#### Node.js

![Node.js in-memory string parsing times](strings-node.svg)

#### Chromium

![Chromium in-memory string parsing times](strings-browser.svg)

### File imports

These [raw measurements](typing.json) compare native csv-parser rules
(`true`), compatible conversion (`'papaparse'`) and Papa Parse 5.7.2
(`true`). The [benchmark page](https://vincentlaucsb.github.io/csv-parser/javascript/benchmarks.html)
also shows typing off. The charts here show median milliseconds with
Quail running serially (1) or with four warm workers (4) and Papa Parse
running on the calling thread.
Lower is faster.

#### Node.js

![Node.js file import times](typing-node.svg)

#### Chromium

![Chromium File import times](typing-browser.svg)

After building, run `npm run benchmark:typing` from `javascript/` with
Playwright Chromium installed. This generates four 500,000-row CRLF files
covering numbers, mixed data, timestamps and text. There is no header
or trailing newline. Values have identical results under both policies.
We compare each cell with Papa Parse after timing and fail on unexpected
serial fallback. Node times Quail's `parseFile(path)` and Papa's UTF-8
file read plus string parse. Chromium gives both parsers a local `File`.
Both measure through JavaScript row construction.

Within each typing group the runner alternates method order for two
warmups and six measured rounds. The report records hardware, versions,
input and SIMD hashes and individual timings. To refresh the SVGs from
these measurements, rebuild the [docs](../DEVELOPMENT.md#preview-the-documentation)
and run `node tests/docs.mjs --write-charts` from `javascript/`.

The earlier comparisons below use Papa-compatible rules wherever typing
is enabled. Their historical `true` corresponds to today's `'papaparse'`.

## Node.js file imports

Use `await csv.parseFile(path)` on Node. The 73.6 MB payroll file took
**165.5 ms with eight workers**, 351.7 ms with the original serial approach
and 783.7 ms with Papa Parse. A new pool took 174.3 ms. For an already
opened Blob, `csv.parse(blob)` also supports workers. In this benchmark
creating a disk-backed Blob and parsing it took 277.5 ms.

### Path to fully populated rows

[Raw measurements](node.json) on Node 26.15.0, Windows, Core i5-12400,
12 available logical CPUs. Median milliseconds over six measured rounds.
The serial column includes `readFile` and synchronous WASM parsing. The
one-worker column forces serial execution through `parseFile`. Automatic
selection used the serial path on clean and Unicode, and eight workers on
the remaining inputs. The last row enables dynamic typing. The other two
libraries have different casting semantics and are omitted from that row.

| File | Automatic | Serial | Forced 1 | Blob auto | Papa Parse | csv-parse | fast-csv |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Clean 200k, 11.4 MB | 69.8 | 65.2 | 68.3 | 71.8 | 70.4 | 299.6 | 735.7 |
| Quoted 200k, 16.9 MB | 48.2 | 81.2 | 83.4 | 58.0 | 141.9 | 360.1 | 877.5 |
| Multilingual 50k, 4.3 MB | 19.8 | 20.4 | 18.3 | 20.5 | 34.0 | 121.0 | 248.6 |
| Payroll, 73.6 MB | 165.5 | 351.7 | 372.2 | 277.5 | 783.7 | 1517.5 | 4010.7 |
| Wide quoted 240k, 85.6 MB | 140.5 | 282.2 | 274.9 | 208.5 | 233.2 | 1280.5 | 2660.6 |
| Payroll, typed | 154.5 | 390.1 | 400.9 | 239.2 | 1427.2 | — | — |

**Automatic speedup** is the competing method's median divided by the
automatic path's median. The clean file illustrates that the file API
can cost a little more than reading a Buffer directly for smaller files.

| File | vs serial | vs Papa Parse | vs csv-parse | vs fast-csv | Fresh pool ms |
| --- | ---: | ---: | ---: | ---: | ---: |
| Clean | 0.93× | 1.01× | 4.29× | 10.54× | 65.0 |
| Quoted | 1.68× | 2.94× | 7.47× | 18.20× | 70.4 |
| Multilingual | 1.03× | 1.72× | 6.12× | 12.57× | 18.7 |
| Payroll | 2.13× | 4.74× | 9.17× | 24.24× | 174.3 |
| Wide quoted | 2.01× | 1.66× | 9.11× | 18.93× | 164.0 |
| Payroll, typed | 2.52× | 9.24× | — | — | 175.2 |

The [runner](node.mjs) starts each clock with a local path. It includes
opening and reading the file, transfers, decoding, sorting out boundaries,
ordered assembly and JS row construction. Inputs are identical for every
contender. The first record is data. All fixtures use comma and CRLF.

- Papa Parse 5.7.2 receives text from `readFile(path, 'utf8')` with explicit
  delimiter and newline. Its extra empty record after the final CRLF is
  removed only for validation.
- csv-parse 7.0.3 receives a Buffer from `readFile` via `csv-parse/sync`.
- fast-csv 6.2.0 uses its native `parseFile` stream. Every row is collected
  into an array and timing stops on the end event.
- The Blob column includes `openAsBlob`. Node file-backed Blobs cannot be
  cloned to workers. Positioned reads on a single FileHandle were faster.

The engine is initialized before measurement. For the fresh-pool figures
the runner disposes the workers before each of three imports. Two warmups
precede six timed rounds with forward and reverse execution order. Each
invocation is verified against the serial result cell by cell outside
the clock. An unexpected worker fallback aborts the run. The reference
remains live. GC is requested before each invocation and the OS file
cache is warm. This compares complete imports on one machine. Streaming
memory efficiency, time to the first record and cold disk I/O are separate
questions.

### Worker count screen

[Positioned file reads](node-screen.json) and [Blob reads](node-blob-screen.json)
were screened separately. These are three-round warmed medians for paths
with explicit worker counts, in milliseconds.

| File | 2 | 4 | 8 | 12 |
| --- | ---: | ---: | ---: | ---: |
| Clean | 57.7 | 51.5 | 49.2 | 45.7 |
| Quoted | 67.4 | 56.1 | 43.9 | 42.0 |
| Multilingual | 16.9 | 13.2 | 12.2 | 11.7 |
| Payroll | 211.4 | 166.9 | 164.2 | 160.4 |
| Wide quoted | 216.0 | 158.1 | 145.6 | 135.2 |
| Payroll, typed | 242.3 | 181.7 | 153.9 | 156.0 |

Starting eight workers took 32.3 ms on the multilingual fixture compared
with 17.3 ms for forced serial. The clean fixture was close to break-even
on the first call. Automatic parsing therefore starts at 16 MB with four
or more available CPUs. Node selects eight workers on eight or more CPUs,
otherwise four. Twelve workers had diminishing returns and higher memory
cost. Use `{ workers: 1 }` through `{ workers: 32 }` to tune for a particular
deployment. Multiple concurrent engines should share the available CPU budget.

### Reproduction on Node

After the [development setup](../README.md#local-development), set
`PAYROLL` to the existing CSV if the data submodule is absent. Run from
`javascript/`. No browser or browser binaries are needed for this benchmark.

```sh
npm run benchmark:node
npm run benchmark:node -- --screen --reuse
npm run benchmark:node -- --blob-screen --reuse
```

The first command generates the synthetic files. Subsequent commands
reuse them. Reports go to `build/node.json`, `build/node-screen.json` and
`build/node-blob-screen.json`. Set `ONLY` to a fixture name to narrow a run.

## Parallel browser imports

**Use four workers for medium files and cap automatic parallelism at eight.**
At 16.9 MB, four workers saved 49–57 ms per warmed import versus our original
serial build. Eight helped on larger inputs. Twelve used 50% more worker
memory than eight and generally started more slowly. On the 4.3 MB file,
starting even two workers took longer than serial parsing.

The default is serial below 16 MB or with fewer than four logical cores. At 16 MB and up
use four, increasing to eight at 64 MB if at least eight cores are reported.
The crossover lies between sampled sizes and will vary by device.
Override with `await csv.parse(file, { workers: 1 })` or a count
up to 32. Machine, browser, row shape and memory pressure affect the result.

### File to fully populated arrays

[Raw measurements](parallel.json) on Windows, Core i5-12400, 12 logical CPUs,
Chromium 160.0.8195.19, Playwright 1.66.0, Emscripten 6.0.0, SIMD enabled.
Median **milliseconds** over six timed rounds after two warmups. The original
column uses the saved package from before the worker changes with
`csv.parse(await file.arrayBuffer(), options)`. Serial uses the updated
package with `workers: 1`. Bold indicates the automatic policy on this machine.

| Fixture | Papa | Papa worker | Original | Serial | 2 | 4 | 8 | 12 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Quoted 200k | 198.9 | 318.4 | 96.7 | 94.9 | 59.8 | **47.6** | 47.3 | 51.7 |
| Unicode 50k | 43.0 | 75.8 | 29.6 | **32.3** | 20.8 | 20.9 | 19.8 | 19.4 |
| Payroll 73.6 MB | 824.0 | 1037.4 | 338.8 | 337.1 | 235.7 | 144.3 | **130.3** | 135.4 |
| Wide quoted 240k, 85.6 MB | 270.5 | 501.1 | 247.9 | 247.6 | 202.2 | 131.2 | **112.7** | 117.2 |
| Quoted, typed | 305.5 | 370.1 | 105.8 | 100.2 | 68.9 | **49.0** | 44.5 | 47.8 |
| Payroll, typed | 1325.9 | 1539.7 | 338.8 | 355.9 | 251.2 | 152.7 | **123.5** | 120.4 |

Each cell below gives the speedup against **original serial / Papa File /
Papa worker**, computed from unrounded medians.

| Fixture | 2 | 4 | 8 | 12 |
| --- | ---: | ---: | ---: | ---: |
| Quoted | 1.62 / 3.33 / 5.32 | 2.03 / 4.18 / 6.69 | 2.04 / 4.20 / 6.72 | 1.87 / 3.85 / 6.16 |
| Unicode | 1.42 / 2.07 / 3.65 | 1.42 / 2.06 / 3.63 | 1.49 / 2.17 / 3.83 | 1.52 / 2.21 / 3.90 |
| Payroll | 1.44 / 3.50 / 4.40 | 2.35 / 5.71 / 7.19 | 2.60 / 6.32 / 7.96 | 2.50 / 6.09 / 7.66 |
| Wide | 1.23 / 1.34 / 2.48 | 1.89 / 2.06 / 3.82 | 2.20 / 2.40 / 4.45 | 2.12 / 2.31 / 4.28 |
| Quoted, typed | 1.53 / 4.43 / 5.37 | 2.16 / 6.24 / 7.56 | 2.37 / 6.86 / 8.31 | 2.21 / 6.39 / 7.74 |
| Payroll, typed | 1.35 / 5.28 / 6.13 | 2.22 / 8.68 / 10.08 | 2.74 / 10.73 / 12.46 | 2.81 / 11.01 / 12.79 |

### First call with fresh workers

Median milliseconds over three calls, disposing every pool before each call.
The page and filesystem caches are warm. Each engine has already been created.
The initial ESM import plus `createCSV()` took 7.7–11.1 ms separately.
Papa creates its own worker for every `worker: true` invocation.

| Fixture | Papa | Papa worker | Original | Serial | 2 | 4 | 8 | 12 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Quoted | 134.8 | 280.8 | 93.0 | 85.6 | 68.5 | 59.1 | 60.5 | 79.9 |
| Unicode | 47.4 | 76.3 | 37.3 | 24.3 | 33.9 | 35.5 | 43.5 | 52.8 |
| Payroll | 930.7 | 1031.1 | 383.7 | 330.2 | 222.3 | 150.7 | 153.9 | 177.8 |
| Wide | 297.8 | 552.7 | 262.5 | 240.0 | 207.5 | 143.9 | 130.4 | 167.8 |
| Quoted, typed | 339.0 | 417.0 | 110.6 | 121.1 | 93.8 | 67.0 | 66.5 | 88.3 |
| Payroll, typed | 1423.7 | 1547.9 | 362.4 | 344.1 | 255.7 | 167.4 | 138.8 | 180.9 |

Playwright selects a disk-backed File once. Methods alternate forward and
reverse order. The timer starts at the API call, before the first read, and
ends after all rows exist in order. The picker and correctness checks are
outside it. Each invocation is checked against the same serial reference
cell by cell with signed zero and Date equality. All datasets use comma,
CRLF, header as data, and a final CRLF. Papa's extra final empty record is
removed only for comparison. Unexpected serial fallback fails the run.
The reference and other idle pools remain live. No forced GC runs during
timings. Outliers matter. The plain payroll calls with eight workers ranged
from 126.8 to 145.0 ms. A four-worker call took 376.6 ms.

### Serial regression check

A [focused check](serial-before.json) found that plain quoted imports on the
first worker build took 83.8 ms versus 77.8 ms on the original serial build.
The final output policy checks short fields for stray quotes with one masked
SIMD comparison when 16 bytes remain. It preserves the existing scalar and
doubled-quote checks. [Repeating the check](serial.json) gave 78.65 ms
versus 80.45 ms on the original, winning 14 of 20 paired rounds. The
microbenchmark supports retaining the change, with no clear remaining
slowdown on this input. Use the full comparison for other workloads.

### Where time and memory go

The [initial screen](screen.json) compared receiver materialization with
building rows on four workers and sending them via structured clone.
For the two measured calls, median transfer / clone times were 58.7 / 82.3 ms
on quoted, 25.0 / 28.8 on Unicode, and 151.8 / 306.7 on payroll. The final
build keeps receiver construction, skips ASCII offset conversion with SIMD
and lowers the initial worker heap from about 16 MiB to 4 MiB.

[Separate diagnostics](profile.json) give medians over five warm eight-worker
runs. Worker columns sum milliseconds across all slices **within** a run.
They overlap each other and the main thread. Copy covers allocation and
input transfer to WASM, scan includes speculation, unescaping and optional
typing, pack copies output into transferable buffers. Message time includes
dispatch and delivery delays while the receiver is busy. Queue time measures
waiting for earlier replies after delivery. Neither is pure transport cost.
Clock rounding across worker contexts can give small negative dispatch
estimates in the raw data. Treat sub-millisecond differences as noise.

| Fixture | Wall | Read | Copy | Scan | UTF-16 | Pack | Dispatch | Delivery | Queue | Decode | Build rows | Assembly overhead | Result MiB |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Quoted | 44.9 | 98.1 | 2.6 | 64.9 | 0.7 | 8.6 | 1.5 | 56.5 | 62.6 | 2.9 | 23.5 | 0.1 | 36.3 |
| Unicode | 23.1 | 42.3 | 0.6 | 12.8 | 1.4 | 2.3 | 1.0 | 17.5 | 30.1 | 6.5 | 8.8 | 0.0 | 10.1 |
| Payroll | 134.1 | 231.4 | 9.5 | 226.5 | 3.8 | 28.9 | 2.9 | 472.0 | 37.1 | 16.1 | 97.3 | 0.3 | 115.2 |
| Wide | 122.2 | 283.1 | 12.5 | 193.0 | 6.6 | 30.8 | 8.3 | 326.6 | 32.9 | 52.9 | 39.0 | 0.2 | 45.2 |
| Quoted, typed | 42.7 | 98.4 | 2.4 | 88.7 | 0.7 | 10.4 | 1.4 | 25.5 | 44.4 | 2.3 | 19.3 | 0.0 | 26.0 |
| Payroll, typed | 122.8 | 260.6 | 9.9 | 352.8 | 2.9 | 41.0 | 7.7 | 229.0 | 35.2 | 11.0 | 79.0 | 0.3 | 90.6 |

Rows append in order as they are built, so assembly overhead only measures
the surrounding batch loop. Main-thread decoding and construction together
took about 113 of 134 ms on plain payroll. More workers have limited scope
to reduce that cost. Each worker reported 4.125 MiB of WASM capacity on these
inputs, or 16.5 / 33 / 49.5 MiB for 4 / 8 / 12 workers. Result MiB is a
Chromium CDP heap delta after GC with and without the returned rows.
These measurements exclude process peak RSS, transient input and output
buffers, worker JS heaps and other browser costs.

### Reproducing worker measurements

Follow the [setup below](#reproduction). Run from `javascript/` with
`PAYROLL` set if the data submodule is absent. To include the original
build, set `BASELINE_DIST` to its unmodified pre-worker `dist/` directory.
Omit it to compare the current serial path with workers and both Papa modes.

```sh
node benchmarks/parallel.mjs screen
npm run benchmark:parallel
node benchmarks/parallel.mjs profile
# Optional focused serial check with BASELINE_DIST set
node benchmarks/parallel.mjs serial
```

Scripts regenerate the fixtures, including the repository's wide quoted
profile at 240,000 rows, and write `build/{screen,parallel,profile,serial}.json`.
Set `ONLY` to `quoted`, `unicode`, `payroll` or `large` to reuse a generated
fixture and run just that case. The original screen predates the final
heap and ASCII optimizations. The file-only comparison below predates
automatic parallel parsing.

## Browser file imports

For a file picker or drag-and-drop importer, measure from an existing browser
`File` to fully populated rows. [Raw file samples](files.json) include the
file read, decoding, parsing, WASM transfers and JavaScript row construction.
Times are median milliseconds. Each cell shows **plain / typed**. All three
paths start with the same selected local file.

| Fixture | WASM via arrayBuffer() | Papa File API | Papa via text() |
| --- | ---: | ---: | ---: |
| Clean 200k | 67.10 / 74.15 | 74.40 / 195.30 | 79.10 / 181.05 |
| Quoted 200k | 93.55 / 98.20 | 129.70 / 264.40 | 135.30 / 264.30 |
| Multilingual + emoji 50k | 26.40 / 30.95 | 37.80 / 77.25 | 42.80 / 70.00 |
| Mixed 100k | 37.50 / 38.20 | 34.00 / 124.50 | 37.20 / 119.65 |
| California payroll | 316.95 / 366.60 | 757.85 / 1335.45 | 770.35 / 1346.20 |

Playwright selects each local fixture through a file input. The clock starts
before `file.arrayBuffer()`, `Papa.parse(file, …)` or `file.text()`. The direct
Papa test waits for its completion callback. Each reader uses a comma and
CRLF with the header treated as data. After timing we remove Papa's extra
empty record for the final CRLF and compare every field, including dates and
signed zero. File selection and engine initialization are outside the timing.
Two warmups precede six measured rounds covering all six execution orders.
Repeated reads can benefit from the OS file cache. This measures a warmed
browser import. Cold disk speed and UI responsiveness need separate measurements.

## In-memory strings and serialization

[Raw paired samples](results.json) contain milliseconds, file hashes, engine
versions, CPU and OS. This run used a Core i5-12400 on Windows, Chromium
160.0.8195.19, Playwright 1.66.0 and Emscripten 6.0.0. The WASM build used
`-O3 -flto -msimd128 -msse2` on a single thread. The shared C++ baseline is
`d4badeae`. Each cell shows **WASM ms / Papa ms** and the ratio of Papa's
median to WASM's median. Higher ratios favor WASM.

Plain parse reads text into arrays of strings. Typed parse reads the same text
with `dynamicTyping: true`. Both write tests start with arrays of strings.
Write string measures `unparse(rows)` and write Blob measures `toBlob(rows)`
against Papa's `unparse` plus the browser's Blob constructor.

Every fixture uses JavaScript strings. The `unicode` fixture mixes accented
Latin text, Japanese, Devanagari, Greek and emoji. For example, 🦔 occupies
four UTF-8 bytes in WASM and two UTF-16 code units in JavaScript. ASCII text
uses one of each, so the same field offsets work in both representations.

| Fixture | Plain parse | Typed parse | Write string | Write Blob |
| --- | ---: | ---: | ---: | ---: |
| Clean 200k | 67.0 / 80.2 (1.20×) | 80.7 / 167.2 (2.07×) | 67.5 / 202.8 (3.00×) | 63.3 / 293.9 (4.64×) |
| Quoted 200k | 85.3 / 141.5 (1.66×) | 95.3 / 245.3 (2.57×) | 83.6 / 238.8 (2.86×) | 78.9 / 307.9 (3.90×) |
| Multilingual + emoji 50k | 28.6 / 23.8 (0.83×) | 34.7 / 61.8 (1.78×) | 31.9 / 46.3 (1.45×) | 23.4 / 67.3 (2.87×) |
| Mixed 100k | 38.4 / 34.3 (0.89×) | 41.2 / 116.8 (2.83×) | 34.2 / 101.8 (2.98×) | 30.7 / 122.3 (3.98×) |
| California payroll | 318.7 / 665.8 (2.09×) | 358.1 / 1258.7 (3.51×) | 341.3 / 926.4 (2.71×) | 327.8 / 1052.3 (3.21×) |

The focused quoted-data write to the origin private file system took **121.8 ms
vs 297.6 ms (2.44×)** including serialization, stream creation, writing and
closing. Papa passed its string to the same browser file API. Timing varies
with garbage collection, device, engine and data. Plain parsing of the multilingual
and mixed data favored Papa in this run. These observations are not CI gates.

## Direct comparison of offset conversion

The [offset samples](offsets.json) compare the previous JavaScript conversion
with the WASM conversion in the same Chromium page. The file includes hashes
of both builds. Three independent runs each used two warmups and six measured
pairs. The table shows median elapsed milliseconds across 18 samples per
implementation. The final column is the median of the 18 individual
`100 × (previous / wasm − 1)` throughput changes.

| Multilingual + emoji 50k | JS offsets | WASM offsets | Paired change |
| --- | ---: | ---: | ---: |
| Plain parse | 30.25 | 29.85 | +9.4% |
| Typed parse | 34.05 | 30.35 | +3.5% |
| Write string | 29.95 | 30.20 | −2.4% |
| Write Blob | 21.50 | 20.90 | +3.5% |

Plain parsing won 12 of 18 pairs, but the median change varied from +12.9%
when the new build ran first to −5.8% when it ran second. Typed reads and
Blob writes also varied by order. String writes showed a small slowdown.
The ASCII control, which skips conversion in both builds, varied from −3.7%
to +3.8% across operations. These measurements do not establish a consistent
end-to-end speedup. The Papa comparison uses separate runs.

To compare two builds, save the old `dist/` directory before rebuilding.
Set `BASELINE_DIST` to the saved directory and run `npm run benchmark`.
This compares the clean and multilingual fixtures and writes
`build/comparison.json`. Unset the variable for the full Papa suite.

## Bulk decoding and batch size

We kept 4,096 rows per batch. It gave the lowest isolated decoding time on
all three fixtures. Full parses varied more, especially when allocating
the final rows. The [raw samples](decode.json) cover two independent Chromium
runs, each with two warmups and six timed rounds in all six orders. Values
below are pooled medians in milliseconds. Each cell reads **256 / 4,096 /
16,384 rows**.

| Fixture | Decode only | Extract fields | Parse string | Parse UTF-8 bytes |
| --- | ---: | ---: | ---: | ---: |
| Multilingual 50k | 5.35 / 5.25 / 6.90 | 4.40 / 4.30 / 4.30 | 25.85 / 24.80 / 25.75 | 18.95 / 18.70 / 20.70 |
| Clean 200k | 1.50 / 1.40 / 1.60 | 19.40 / 23.45 / 20.25 | 60.60 / 63.05 / 59.15 | 60.75 / 49.55 / 52.80 |
| Quoted 200k | 2.35 / 2.20 / 6.75 | 20.30 / 19.25 / 23.25 | 83.80 / 86.10 / 92.65 | 71.00 / 71.30 / 72.65 |

The isolated tests replay batches prepared from Papa's parsed fields.
Decode measures fatal UTF-8 decoding of prepacked bytes. Extraction slices
already decoded strings with precomputed UTF-16 offsets and builds arrays.
These timings exclude scanning, offset conversion and other work in the full
parser. The two full tests pass strings or existing UTF-8 bytes to the public
API and compare every field with Papa outside the timer. Converting a string
to bytes before the byte-input test is outside the measurement. Use the byte
path when the source already provides bytes.

After the normal build, run the following from `javascript/` with Emscripten
active. The alternate SIMD builds stay in `build/`. Each invocation writes a
single run to `build/decode.json`.

```sh
node scripts/build.mjs --decode-benchmark
node benchmarks/decode.mjs
```

## Field strings and row arrays

The current implementation preallocates each row at its final width and
slices the decoded text using field offsets. We kept it after testing
alternatives in Chromium. The [raw measurements](materialize.json) include
full parse times in milliseconds and retained JavaScript heap bytes. Each
test used two warmups and six measured runs. Heap sampling ran separately
after warming both builds. We measured the change in used JS heap after
garbage collection while holding one result. These numbers exclude WASM
linear memory and do not measure peak process memory.

| Experiment | Input | Median ms, current → trial | Retained MiB, current → trial |
| --- | --- | ---: | ---: |
| Grow rows with push | Clean | 64.80 → 71.45 | 36.3 → 43.2 |
| JS short-string cache | Clean | 64.80 → 71.70 | 36.3 → 23.3 |
| WASM short-string cache | Payroll | 322.35 → 372.60 | 115.2 → 78.4 |
| Adaptive cache | Typed multilingual | 42.20 → 31.85 | 8.8 → 4.4 |
| Adaptive cache | Mixed, strings | 30.25 → 36.30 | 18.2 → 15.2 |
| Split decoded batch | Clean | 62.60 → 79.65 | 36.3 → 30.5 |

Compare each prototype only with its own control. The initial five-way
screen (`trial`) included a plain indexed loop, push, substring and a
2,048-slot cache with exact string checks. Subsequent paired runs alternated
order. The `native` and `native_extra` trials identified matching 2–12 byte
fields in WASM and reused the JS string through a compact slot index. The
`adaptive` trial skipped most digit-prefixed values, allowed longer non-ASCII
values and disabled lookups after a batch with fewer than one hit per eight
cells. It saved memory on repeated text but regressed on other inputs.
The `split` trial inserted NUL between completed fields and used a bulk
string split for eligible input. It was slower on all six fixtures.

The `direct` and `direct_repeat` trials isolated the untyped array loop
from type tags and header handling. Across twelve pairs the median throughput
change on clean data was −0.2%, and the retained heap was unchanged. There
was no repeatable overall gain. These prototypes are outside the package.

To compare another implementation, preserve the current `dist/` in a
separate directory, build the candidate, set `BASELINE_DIST` to the saved
directory, and run `npm run benchmark -- --materialize`. Supply the payroll
fixture as described below. The command checks plain array output against
the saved build, includes a 100k-row control of unique eight-digit hex
identifiers, and writes `build/materialize.json`. Unset `BASELINE_DIST`
before running the full Papa comparison.

## Reproduction

With Python 3, Node and an active Emscripten SDK, run from `javascript/`.

```sh
git -C .. submodule update --init tests/data
npm ci --ignore-scripts
npx playwright install chromium --only-shell
npm run build
npm run benchmark -- --files
npm run benchmark
```

Alternatively set `PAYROLL` to a local copy of `2015_StateDepartment.csv`
and omit the submodule command. Set `PYTHON` if the interpreter is not named
`python`. File imports write `build/files.json`, and the string benchmark
writes `build/results.json`. Archive the results with the
tested revision. Fixture generation uses the repository's standard eight-column
generator for clean and quoted rows. `fixtures.py` adds multilingual and mixed
profiles. The payroll file comes from csv-data revision `d20bd6d8` and contains
246,498 rows including its header.

Each fixture is loaded into a fresh page. The in-memory benchmark removes one terminal
newline for consistent row counts and includes the header as an ordinary row.
It warms each pair twice, then measures six rounds with alternating order.
The timer includes the complete call and materialized result, including input
encoding, all WASM boundary costs and output decoding or Blob construction.
Loading, initialization and preparing the same array of strings for both
writers are outside the timers. Writers use LF and omit the terminal newline.
Each pair is verified after timing, cell by cell with signed-zero and date
checks for parses, and by full string comparison for text, Blobs and files.
