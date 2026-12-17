# How to import and use Quail CSV

After [installing the package](quickstart.md), import `quail-csv/single`
in a browser app. It includes the parser, both WebAssembly variants and
the worker in one JavaScript file. Initialize it once and reuse the instance.

```js
import { createCSV } from 'quail-csv/single';

const csv = await createCSV();
const rows = csv.parse('city,count\nTucson,7', { header: true, dynamicTyping: true });
console.log(rows[0].count); // 7
```

## Vite

Save the example above as `main.js`. Put this `index.html` beside it.

```html
<!doctype html>
<title>Quail CSV</title>
<script type="module" src="./main.js"></script>
```

```sh
npm install -D vite
npx vite
```

Open the local address Vite prints and check the console for `7`.
Run `npx vite build` for production. No additional plugins or asset
paths are needed.

## Webpack

Save the same JavaScript example as `src/index.js`. In a fresh project, set
`"type": "module"` in `package.json`.

```sh
npm install -D webpack webpack-cli
npx webpack --mode production
```

Load the resulting script from an `index.html` in the project root.

```html
<!doctype html>
<title>Quail CSV</title>
<script defer src="./dist/main.js"></script>
```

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

Serve either HTML example with `python -m http.server 8000 --bind 127.0.0.1`
and open `http://127.0.0.1:8000/`. See the [file picker example](quickstart.md#browser-without-a-bundler)
to try a local CSV.

## Node.js and separate browser assets

In Node.js, use `import { createCSV } from 'quail-csv'` and
`await csv.parseFile('cities.csv')`. The same entry point works in
browsers when you prefer separate assets and a smaller initial download.
It loads only the supported parser variant and starts workers as needed.

Copy `dist/` to a public directory, keep the files together and import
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
