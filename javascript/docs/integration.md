# How to import and use Quail CSV

After [installing the package](quickstart.md), use the same import in
your browser app and in Node.js.

(vite)=
(webpack)=
## Vite and Webpack

Put this in an existing JavaScript or TypeScript module. Both bundlers
include Quail's WebAssembly and worker code automatically. You don't
need a plugin, a copy step or a change to `index.html`.

```js
import { createCSV } from 'quail-csv';

const csv = await createCSV();
const rows = csv.parse('city,count\nTucson,7', { header: true, dynamicTyping: true });
console.log(rows[0].count); // 7
```

### Parallel file reads

Pass a `File` or `Blob` directly to the same instance. Calling
`file.text()` first gives Quail a string, which it parses on the
calling thread.

```js
const records = await csv.parse(file, { header: true });
```

Quail [chooses a worker count](workers.md) based on file size and
available CPUs. To request four workers, pass `{ header: true, workers: 4 }`.
Reuse `csv` across files and call `csv.dispose()` when you're done.

### What goes in the bundle?

Vite and Webpack both select the same file through the package's
`browser` export condition. It includes both WebAssembly builds. Quail
uses SIMD to check several bytes at once when supported and the scalar
build otherwise. Either build can use workers.

If your bundler ignores the `browser` condition, import from
`'quail-csv/single'` to select that file explicitly.

## No bundler

Copy just `node_modules/quail-csv/dist/single.js` beside `index.html`.
You can also <a href="_static/single.js" download="single.js">download single.js from these docs</a>.

```html
<!doctype html>
<title>Quail CSV</title>
<pre id="output"></pre>
<script type="module">
  import { createCSV } from './single.js';
  const csv = await createCSV();
  const rows = csv.parse('city,count\nTucson,7', { header: true, dynamicTyping: true });
  document.querySelector('#output').textContent = JSON.stringify(rows, null, 2);
</script>
```

Serve this example with `python -m http.server 8000 --bind 127.0.0.1`
and open `http://127.0.0.1:8000/`. See the [file picker example](quickstart.md#browser-without-a-bundler)
to try a local CSV.

## Node.js and separate browser assets

In Node.js, use `import { createCSV } from 'quail-csv'` and
`await csv.parseFile('cities.csv')`. Node loads only the WebAssembly
build it needs and starts workers on demand.

For a smaller initial browser download or a site that blocks Blob workers,
copy `dist/` to a public directory, keep the files together and import
`createCSV` from the served `index.js`. Serve `.wasm` as `application/wasm`
and `.js` and `.mjs` as JavaScript. Preserve the license notices.

## Troubleshooting

- **A module request returns HTML.** Check the base path and any fallback
  route that serves the app shell for missing files.
- **Initialization fails.** Check the browser console for restrictions on
  WebAssembly compilation.
- **A large file runs serially.** The single file creates workers from Blob
  URLs. If your site's policy blocks them, use the separate files with a
  same-origin worker. Check the [worker thresholds](workers.md) as well.
- **The engine reports that it is busy.** Await the pending operation.
  A string or Blob already returned by the writer remains valid after
  later calls.
