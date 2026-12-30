---
hide-toc: true
---

# Quail CSV

```{raw} html
<div class="js-intro">
  <div>
    <p class="tagline">Small bird. Big files.</p>
    <p>Read and write CSV in browsers and Node.js with a WebAssembly engine, TypeScript types and zero runtime dependencies.</p>
    <div class="js-actions">
      <a class="js-primary" href="../web-viewer/">
        <svg width="18" height="18" viewBox="0 0 18 18" aria-hidden="true" fill="none" stroke="currentColor" stroke-width="1.5">
          <rect x="1" y="2" width="16" height="14" rx="2"/>
          <path d="M1 7h16M1 11.5h16M7 7v9"/>
        </svg>
        Open viewer
      </a>
      <a href="playground.html">Open playground →</a>
    </div>
  </div>
  <div class="quail-art">
    <img src="_static/quail.webp" width="256" height="256" alt="A running California quail with a comma-shaped plume">
  </div>
</div>
```

## From text to records

[Install Quail CSV](quickstart.md) from [npm](https://www.npmjs.com/package/quail-csv)
with `npm install quail-csv`.

```js
import { createCSV } from 'quail-csv';

const csv = await createCSV();
const text = 'species,count\nCalifornia,7\nMountain,3';
const rows = csv.parse(text, { header: true, dynamicTyping: true });

console.log(rows[0]); // { species: 'California', count: 7 }
console.log(csv.unparse(rows, { delimiter: '\t' }));
```

Reuse `csv` for the next file. The same import works in Node.js, Vite
and Webpack. See [browser integration](integration.md) for parallel file
reads and plain HTML.

## CSV in the wild

```{raw} html
<dl id="csv-cases">
  <div>
    <dt>Quoted commas</dt>
    <dd><code>'"Ojai<mark>,</mark> CA",7'</code>
      Two fields. The city and state stick together.</dd>
  </div>
  <div>
    <dt>Escaped quotes</dt>
    <dd><code>'"<mark>""</mark>Duck!<mark>""</mark> she said."'</code>
      You get <samp>"Duck!" she said.</samp></dd>
  </div>
  <div>
    <dt>Multiline notes</dt>
    <dd><code>'7,"at dawn<mark>\n</mark>by the creek"'</code>
      Two lines, one record.</dd>
  </div>
  <div>
    <dt>Windows and Unix line endings</dt>
    <dd><code>'Ojai,7<mark>\r\n</mark>Bend,3<mark>\n</mark>'</code>
      Quail reads both, even in the same file.</dd>
  </div>
  <div>
    <dt>Surprise! It's a TSV.</dt>
    <dd><code>'city<mark>\t</mark>count\nOjai<mark>\t</mark>7'</code>
      The viewer auto-detects the delimiter. In JavaScript, pass
      <samp>{ delimiter: '\t' }</samp>.</dd>
  </div>
  <div>
    <dt>Comments above the header</dt>
    <dd><code>'<mark># Dawn</mark>\ncity,count\nOjai,7'</code>
      Pick the header row in the viewer to skip the opening notes.</dd>
  </div>
</dl>
```

<a href="../web-viewer/"><strong>Try your biggest CSV</strong></a>.
Jump to the last row, fix a typo and save a copy. Your file stays on
your device. You can [install the viewer and work offline](viewer.md#take-it-offline).

## Papa Parse walked so Quail CSV could fly.

How long does it take to turn a file into 500,000 JavaScript arrays?

```{raw} html
<figure id="file-race" hidden>
  <div class="lab-toolbar">
    <label>Runtime
      <select name="runtime">
        <option value="browser">Chromium</option>
        <option value="node">Node.js</option>
      </select>
    </label>
    <label>File
      <select name="file"></select>
    </label>
    <span>Lower is faster</span>
  </div>
  <ul aria-live="polite">
    <li data-series="papaTyped"><span>Papa Parse</span> <b></b></li>
    <li data-series="native1"><span>Quail CSV · 1 thread</span> <b></b></li>
    <li data-series="native4"><span>Quail CSV · 4 workers</span> <b></b></li>
  </ul>
  <figcaption>
    Median of six file imports on a Core i5-12400. Papa Parse ran on the
    calling thread. Quail reused its worker pool for parallel reads.
    Both used <code>dynamicTyping: true</code>. We checked every cell.
  </figcaption>
</figure>
<script type="module" src="_static/comparisons.js"></script>
<noscript>Enable JavaScript for the chart or <a href="_static/typing.json">get the measurements</a>.</noscript>
```

[See the full benchmark gallery →](benchmarks.md)

## Choose an input

| You have | Use | Result |
| --- | --- | --- |
| CSV text or UTF-8 bytes | `csv.parse(input)` | Rows immediately |
| A browser file or Blob | `await csv.parse(file)` | Rows after the read |
| A Node.js path or file URL | `await csv.parseFile(path)` | Rows after the read |
| An array of records | `csv.toBlob(rows)` | A downloadable CSV |

See [reading and writing](io.md) for file examples or
[workers and memory](workers.md) for large imports.

```{toctree}
:hidden:
:caption: Start here

quickstart
How to import and use <integration>
Viewer & editor guide <viewer>
Playground <playground>
```

```{toctree}
:hidden:
:caption: Guides

io
typing
workers
```

```{toctree}
:hidden:
:caption: Reference

api
benchmarks
Quail CSV on npm ↗ <https://www.npmjs.com/package/quail-csv>
```

## Related projects

<a href="../index.html">C++ documentation</a> ·
<a href="../python/index.html">Python bindings</a> ·
[Source on GitHub](https://github.com/vincentlaucsb/csv-parser/tree/master/javascript)
