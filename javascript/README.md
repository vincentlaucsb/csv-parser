# Quail CSV

**Small bird. Big files.**

Parse CSV into JavaScript arrays or records and write it back as text, a Blob, or a file.
Quail CSV ships the [csv-parser](https://github.com/vincentlaucsb/csv-parser)
C++ scanner and writer as precompiled WebAssembly, with TypeScript declarations
and zero runtime dependencies.

[Documentation](https://vincentlaucsb.github.io/csv-parser/javascript/) ·
[CSV viewer and editor](https://vincentlaucsb.github.io/csv-parser/web-viewer/) ·
[Interactive playground](https://vincentlaucsb.github.io/csv-parser/javascript/playground.html) ·
[TypeScript API](https://vincentlaucsb.github.io/csv-parser/javascript/api.html)

Open the viewer and drop in your biggest CSV. Fix a typo, save a copy
and [take Quail offline](https://vincentlaucsb.github.io/csv-parser/javascript/viewer.html#take-it-offline).
Your file stays on your device.

## Installation

```sh
npm install quail-csv
```

Both ES module imports share the [v1 API](https://vincentlaucsb.github.io/csv-parser/javascript/api.html).
We test on Node.js 22, 24 and 26 and in Chromium, Firefox and WebKit.

In browser apps, import `createCSV` from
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

## Upgrading from 0.1

Check your blank rows. A row with zero fields now throws a `TypeError`.
Use `csv.unparse([['']])` for one empty cell and `csv.unparse([])` for an
empty file. Quail also quotes a leading U+FEFF in the first field so
you get that character back on the next read.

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

By default, Quail CSV returns every field as a string. Use
`dynamicTyping: true` for Quail CSV type inference or
`dynamicTyping: 'papaparse'` for Papa Parse 5.7.2 rules.
An options object starts with Quail CSV's defaults. Use `number: true`
for default numeric conversion or customize how identifiers and large
integers are handled.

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

Starting a worker pool for a small file can take longer than parsing it.
Have a batch of files to import? Reuse the same instance so you pay
that cost once.

**Node.js file imports with type inference** · Median milliseconds for
500,000 rows on a Core i5-12400, including file reads. Lower is faster.
The four-worker runs reuse a warm pool. With `dynamicTyping: 'papaparse'`,
Quail CSV applies Papa Parse's rules to each field.

![Node.js file imports with Quail CSV type inference, Quail CSV with Papa Parse rules and Papa Parse](https://raw.githubusercontent.com/vincentlaucsb/csv-parser/master/javascript/benchmarks/typing-node.svg)

[Compare in-memory strings and files in Node.js and Chromium](https://vincentlaucsb.github.io/csv-parser/javascript/benchmarks.html).

The [Chromium file benchmark](https://github.com/vincentlaucsb/csv-parser/tree/master/javascript/benchmarks#parallel-browser-imports)
includes file reads, communication, decoding and JavaScript row construction.
See the report for cold calls, other worker counts and run-to-run variation.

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
npx playwright install chromium firefox webkit --only-shell
npm run build
npm test
npm run test:runtimes -- firefox webkit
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
