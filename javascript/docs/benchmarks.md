# Benchmarks

[Node.js](#nodejs) · [Chromium](#chromium) · [Method](#method) ·
<a href="_static/strings.json" download>String data</a> ·
<a href="_static/typing.json" download>File data</a>

Median time to parse 500,000 rows and construct JavaScript arrays.
**Lower is faster.** Both libraries parse in-memory strings on the
calling thread. The file charts show Quail running serially (1) and
with four workers (4). Papa Parse runs on the calling thread.

**Native** uses `dynamicTyping: true`. **Compat** uses
`dynamicTyping: 'papaparse'`. Compare both with **Papa on** for typed
values. Compare **Quail off** with **Papa off** for string output.
See [how the rules differ](typing.md).

## Node.js

### In-memory strings

Both parsers start with the same JavaScript string. The timer excludes
file I/O and includes Quail's UTF-8 encoding for WebAssembly.

```{raw} html
<div id="node-memory" class="comparison" data-runtime="node" data-memory></div>
```

### Files with dynamic typing

Quail calls `parseFile(path)`. Papa Parse reads the same file with
`readFile(path, 'utf8')` and calls `Papa.parse(text)`. Both timings include
the file read.

```{raw} html
<div id="node-typed" class="comparison" data-runtime="node" data-typed></div>
```

### Files with typing off

```{raw} html
<div id="node-strings" class="comparison" data-runtime="node"></div>
```

## Chromium

### In-memory strings

The browser reads the file into a string once before timing. Quail and
Papa Parse then parse the same string synchronously.

```{raw} html
<div id="browser-memory" class="comparison" data-runtime="browser" data-memory></div>
```

### Files with dynamic typing

Both parsers receive the same local `File`. The timings include file reads,
worker transfers, decoding and row construction.

```{raw} html
<div id="browser-typed" class="comparison" data-runtime="browser" data-typed></div>
```

### Files with typing off

```{raw} html
<div id="browser-strings" class="comparison" data-runtime="browser"></div>
<script type="module" src="_static/comparisons.js"></script>
<noscript>Enable JavaScript to view the charts or download the raw measurements above.</noscript>
```

## Method

```{raw} html
<p id="environment"></p>
```

The string and file runs use the same generated inputs. The parser,
worker pool and file cache are warm. Within each typing group
we alternate the order of the parsers. The files use values where both
conversion modes agree. We check every cell after timing, including each
timestamp's millisecond value.

The numeric file mixes integers, decimals and exponents. Mixed rows
include booleans, empty cells and quoted text. Timestamp rows have an
integer and two UTC timestamps. Text rows include quoted commas.

Charts use [svgplot-wasm](https://www.npmjs.com/package/svgplot-wasm).

## Earlier file comparisons

These separate runs use automatic worker selection with typing off.

### Earlier Node.js results

Median milliseconds over six rounds on Node.js 26.15.0, Windows and a
Core i5-12400 with 12 logical CPUs. Automatic mode uses `parseFile`.
The serial baseline reads a Buffer before synchronous parsing.

| Input | Automatic | Serial | Papa Parse | csv-parse | fast-csv |
| --- | ---: | ---: | ---: | ---: | ---: |
| Clean, 11.4 MB | 69.8 | 65.2 | 70.4 | 299.6 | 735.7 |
| Quoted, 16.9 MB | 48.2 | 81.2 | 141.9 | 360.1 | 877.5 |
| Payroll, 73.6 MB | 165.5 | 351.7 | 783.7 | 1517.5 | 4010.7 |
| Wide quoted, 85.6 MB | 140.5 | 282.2 | 233.2 | 1280.5 | 2660.6 |

The payroll import used eight workers. Starting a fresh pool brought the
median to 174.3 ms. For the smaller clean file, reading a Buffer directly
was slightly faster.

### Earlier browser results

Median milliseconds in Chromium 160 on the same machine, with SIMD enabled.
Serial mode uses `workers: 1`. The timings include reading the file,
transfers, decoding and result assembly.

| Input | Automatic | Serial | Papa Parse |
| --- | ---: | ---: | ---: |
| Multilingual, 4.3 MB | 32.3 | 32.3 | 43.0 |
| Quoted, 16.9 MB | 47.6 | 94.9 | 198.9 |
| Payroll, 73.6 MB | 130.3 | 337.1 | 824.0 |
| Wide quoted, 85.6 MB | 112.7 | 247.9 | 270.5 |

## Reproduce the comparison

After the [development build](quickstart.md), run from `javascript/`.
Both benchmarks generate their own inputs.

```sh
npx playwright install chromium --only-shell
npm run benchmark:strings
npm run benchmark:typing
```

For the earlier file comparisons, initialize the repository's `tests/data`
submodule or set `PAYROLL` to the payroll fixture.

```sh
npm run benchmark:node
npm run benchmark:parallel
```

The [benchmark report and raw measurements](https://github.com/vincentlaucsb/csv-parser/tree/master/javascript/benchmarks)
include worker counts, cold starts and validation details. These numbers
describe one machine. Measure your data and browser before overriding the
[automatic policy](workers.md).
