# Quail CSV

**Small bird. Big files.**

Parse CSV into JavaScript arrays or records and write it back as text, a Blob, or a file.
This experimental ESM package ships the [csv-parser](https://github.com/vincentlaucsb/csv-parser)
C++ scanner and writer as precompiled WebAssembly, with TypeScript declarations
and zero runtime dependencies.

[Documentation](https://vincentlaucsb.github.io/csv-parser/javascript/) ·
[Interactive playground](https://vincentlaucsb.github.io/csv-parser/javascript/playground.html) ·
[TypeScript API](https://vincentlaucsb.github.io/csv-parser/javascript/api.html)

## Installation

```sh
npm install quail-csv
```

For an unpublished build, install the `.tgz` from
[local development](#local-development) instead.

Use a modern browser or Node.js with native ES modules. The package includes
the compiled parser. In browser apps, import `createCSV` from
`'quail-csv/single'` for a self-contained module with embedded workers and
WASM. Without a bundler, copy and serve just `dist/single.js`. See the
[Vite, Webpack and plain HTML examples](https://vincentlaucsb.github.io/csv-parser/javascript/integration.html).

## Quick start

```js
import { createCSV } from 'quail-csv';

const csv = await createCSV();
const input = 'city,visits,open\n"Paris, TX",3,true';
const rows = csv.parse(input);
const records = csv.parse(input, { header: true, dynamicTyping: true });
// [{ city: 'Paris, TX', visits: 3, open: true }]

const text = csv.unparse(rows);
const blob = csv.toBlob(records);
```

Initialize once and reuse the instance. The factory selects SIMD when supported
and otherwise loads the scalar binary. String and byte inputs return synchronously.
A File, Blob or Node.js path read returns a Promise. Await file operations before using the
same instance again.

## Indexed editing

Import `quail-csv/editor` to read pages and edit text without creating
JavaScript arrays for the entire document. This optional entry point
includes its own WebAssembly module. For a browser without a bundler,
serve `dist/editor.js` and `dist/editor_wasm.mjs` together.
The earlier names `openDataFrame` and `IndexedDataFrame` remain aliases
for `openDocument` and its `Document` return type.

```js
import { openDocument } from 'quail-csv/editor';

const doc = await openDocument('id,city\n007,Phoenix\n008,Tucson\n');
try {
    const first = doc.readRows(0, 1); // [['007', 'Phoenix']]
    doc.insertColumn(1, 'status', 'Pending');
    doc.setCell(0, 1, 'Reviewed');
    const bytes = doc.toUint8Array();
} finally {
    doc.dispose();
}
```

Pass UTF-8 text, a Uint8Array or an ArrayBuffer. Defaults are a comma,
double quote and a header row. For headerless TSV use
`{ delimiter: '\t', header: false }`. Row and column positions are zero-based.
Values stay strings. Call `advance(count)` to index more records or
`readRows(offset, count)` to index through a page and return it.
`availableRows`, `complete` and `columns` describe the current index.
For a background scan, call `advance(4096)` in successive worker tasks and
poll `indexedBytes` and `sourceBytes` between tasks. These count original
UTF-8 bytes independently of pending edits. Use `complete` to detect EOF
even when the final row has no newline. Reading the counters does no I/O.
`nRows()` requests the exact count and may scan to the end. Column
insertion and deletion also finish the scan. To append, use
`doc.insertRow(doc.nRows(), cells)`.

For a host that writes asynchronously, call `const save = doc.prepareSave()`,
persist `save.bytes`, then call `save.finish(true)` on success or
`save.finish(false)` on failure. Only a successful acknowledgment of the
latest unmodified snapshot returns true and adopts the new index. A later
edit or save supersedes an earlier snapshot.

### Polling save progress

Use `prepareSaveAsync()` to let timers and worker messages run during a save.
For example, a worker can report the current phase to its host every 100 ms.

```js
async function saveDocument(doc, persist) {
    const timer = setInterval(() => {
        const progress = doc.saveProgress;
        if (progress) postMessage({ type: 'save-progress', ...progress });
    }, 100);
    const save = await doc.prepareSaveAsync().finally(() => clearInterval(timer));
    try {
        await persist(save.bytes);
        return save.finish(true);
    } catch (error) {
        save.finish(false);
        throw error;
    }
}
```

For a progress bar use `completed / total` when `total > 0`. Reset the bar
when `phase` changes. The `indexing` and `reindexing` phases count bytes.
The `writing` phase counts logical data rows. An already indexed document
skips indexing, and a sparse save reuses offsets without reindexing.
Small saves can finish between polls. The snapshot is `undefined` outside
asynchronous preparation. The host owns progress for persistence and
must still acknowledge the save.

While preparation is running, only read `saveProgress` or call `dispose()`.
Other operations reject concurrent use. Disposing closes the document once
the pending WASM call returns and rejects the save. Once the promise resolves,
edits are allowed and invalidate the prepared snapshot as usual.

Run the editor in a worker for interactive use. Large records and the final
byte copy can still block between yields. The synchronous `prepareSave()`
and `toUint8Array()` remain available. The private virtual filesystem retains the source bytes and
needs space for output during saves. WASM32 and device memory limits apply.
Call `dispose()` when the document closes.

## Reading files

```js
// Browser File or Blob
const records = await csv.parse(file, { header: true });

// Node.js path or file URL
const orders = await csv.parseFile('orders.csv', { header: true });
csv.dispose(); // release the worker pool
```

Use `parseFile` for Node.js paths. Passing a filename to `parse` reads it as
literal CSV text. Files of 16 MB or more can use workers automatically.
Pass `{ workers: 1 }` to force serial execution. The complete result is
materialized in memory.

## Dynamic typing

Leave `dynamicTyping` off for strings. Use `true` for native csv-parser
rules or `'papaparse'` for Papa Parse 5.7.2 conversions. An object starts
with native defaults. Use `number: true` for default numeric conversion
or customize how identifiers and large integers are handled.

```js
csv.parse('02108,12,9007199254740993', {
  dynamicTyping: {
    number: { preserveLeadingZeros: true, largeIntegers: 'bigint' },
  },
});
// [['02108', 12, 9007199254740993n]]
```

Use a JSON replacer to serialize bigints as strings. Object mode
requires unique headers and consistent row widths. For details, see
[reading and writing](https://vincentlaucsb.github.io/csv-parser/javascript/io.html),
[dynamic typing](https://vincentlaucsb.github.io/csv-parser/javascript/typing.html)
and [workers](https://vincentlaucsb.github.io/csv-parser/javascript/workers.html).

## Performance and limits

**In-memory strings** · Both parsers receive the same JavaScript string
with 500,000 rows. With native typing on, Quail took 126.2 ms on mixed
data in Node.js and 129.8 ms in Chromium. Papa Parse with typing on took
530.5 ms and 353.8 ms respectively. With typing off, the timestamp-heavy
input in Chromium took 97.6 ms for Quail and 96.7 ms for Papa Parse.
These medians include row creation and exclude file reads.

**Node.js file imports with dynamic typing** · Median milliseconds for
500,000 rows on a Core i5-12400. Lower is faster. Quail runs serially (1)
or with four warmed workers (4). Papa Parse runs on the calling thread.
Both include file reads.

![Node.js file import times for native, compatible and Papa Parse modes](https://raw.githubusercontent.com/vincentlaucsb/csv-parser/master/javascript/benchmarks/typing-node.svg)

[Compare in-memory strings and files in Node.js and Chromium](https://vincentlaucsb.github.io/csv-parser/javascript/benchmarks.html).

The [Chromium file benchmark](https://github.com/vincentlaucsb/csv-parser/tree/master/javascript/benchmarks#parallel-browser-imports)
includes file reads, communication, decoding and JavaScript row construction.
On a Core i5-12400, a 73.6 MB California payroll file took 130 ms with
eight warmed workers, 337 ms with one serial instance and 824 ms with Papa
Parse 5.7.2. With Papa-compatible typing the same paths took 124, 356 and 1,326 ms.
On the 4.3 MB multilingual fixture, starting workers cost more than they
saved. See the report for cold calls, other counts and variability.

The full result lives in JavaScript memory. Large imports can still block
the caller while it constructs rows. Serial parsing needs the entire input
in memory. Workers keep bounded slices except when a single record requires
more space. JS string limits and WASM32 memory still apply. There is no
streaming API, parallel serialization, DataFrame binding or column inference.
See [implementation notes](https://github.com/vincentlaucsb/csv-parser/blob/master/javascript/DEVELOPMENT.md)
for the buffer layout and release procedure.

## Local development

From `javascript/` use Node.js 26 LTS with npm, Python 3 and an activated
Emscripten 6.0.0 SDK. None are required to build the native library.

```sh
npm ci --ignore-scripts
npx playwright install chromium --only-shell
npm run build
npm test
npm run test:package
npm run benchmark:strings
npm run benchmark:typing
npm run benchmark:node
npm run benchmark -- --files
npm run benchmark:parallel
npm run benchmark
```

The package test packs the distribution, checks the file list and installs
it into fresh temporary consumers offline. For benchmarking, initialize the
repository's `tests/data` submodule or set `PAYROLL` to the existing California
fixture. See [benchmark instructions](https://github.com/vincentlaucsb/csv-parser/tree/master/javascript/benchmarks)
and [maintainer notes](https://github.com/vincentlaucsb/csv-parser/blob/master/javascript/DEVELOPMENT.md).
