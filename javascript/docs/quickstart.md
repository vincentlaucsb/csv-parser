# Getting started

Quail CSV is an ES module. Each `createCSV()` call loads an independent
WebAssembly instance. Reuse it across imports to pay that cost just once.

## Install with npm

```sh
npm install quail-csv
```

The package includes the compiled parser and TypeScript declarations.
We test the [v1 API](api.md) on Node.js 22, 24 and 26
and in Chromium, Firefox and WebKit.

## Browser with Vite or Webpack

Add this to your app and pass a `File` from your file picker or drop handler
to `readCSV`. Your bundler includes the worker code and WebAssembly.

```js
import { createCSV } from 'quail-csv';

const csv = await createCSV();

export function readCSV(file) {
  return csv.parse(file, { header: true });
}
```

Use `await readCSV(file)` to get the records. Quail can start
[workers](workers.md) automatically for files of 16 MB or more.
See [browser integration](integration.md) to set the worker count yourself.

## Build a local preview

Build from the
[repository](https://github.com/vincentlaucsb/csv-parser) with Node.js 26,
Python 3 and an activated Emscripten 6.0.0 SDK. In the repository root, run

```sh
cd javascript
npm ci --ignore-scripts
npm run build
npm pack
```

In your application's directory, install the resulting tarball. Adjust the
path to match the location printed by `npm pack`.

```sh
npm install ../csv-parser/javascript/quail-csv-1.0.0.tgz
```

The tarball includes both WASM binaries. Your application does not need a
C++ compiler, the SDK or the development dependencies.

## Node.js

Save this as `cities.mjs` and run `node cities.mjs`.

```js
import { createCSV } from 'quail-csv';

const csv = await createCSV();
const text = 'name,visits\nKyoto,8\nLisbon,2';
const rows = csv.parse(text, { header: true, dynamicTyping: true });
console.log(rows.reduce((sum, row) => sum + row.visits, 0)); // 10
```

Use `await csv.parseFile('cities.csv')` for a path. Passing a path to
`parse` would return a single field containing the filename.

## Browser without a bundler

Copy `dist/single.js` beside this `index.html` and serve the directory over
HTTP, for example with `python -m http.server 8000 --bind 127.0.0.1`.
Open `http://127.0.0.1:8000/` and select a UTF-8 CSV file.

```html
<input type="file" accept=".csv" disabled>
<pre></pre>
<script type="module">
  import { createCSV } from './single.js';
  const picker = document.querySelector('input');
  const output = document.querySelector('pre');
  const csv = await createCSV();
  picker.disabled = false;
  picker.onchange = async () => {
    const file = picker.files[0];
    if (!file) return;
    picker.disabled = true;
    try {
      const rows = await csv.parse(file);
      output.textContent = JSON.stringify(rows.slice(0, 5), null, 2);
    } catch (error) {
      output.textContent = error.message;
    } finally {
      picker.disabled = false;
    }
  };
</script>
```

Using a bundler? See [How to import and use Quail CSV](integration.md). To experiment
without installing anything, open the [playground](playground.md).
For a whole spreadsheet, <a href="../web-viewer/">open the CSV viewer and editor</a>.
