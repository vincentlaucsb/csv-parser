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
      <a class="js-primary" href="playground.html"><svg width="15" height="16" viewBox="0 0 15 16" aria-hidden="true"><path fill="currentColor" d="M2 1l12 7-12 7z"/></svg>Open playground</a>
      <a href="quickstart.html">Get started →</a>
    </div>
  </div>
  <div class="quail-art">
    <img src="_static/quail.webp" width="256" height="256" alt="A running California quail with a comma-shaped plume">
  </div>
</div>
```

## From text to records

Initialize the engine once. Use `header` to name each field and
`dynamicTyping` to turn numeric text into numbers.

```js
import { createCSV } from 'quail-csv';

const csv = await createCSV();
const text = 'species,count\nCalifornia,7\nMountain,3';
const rows = csv.parse(text, { header: true, dynamicTyping: true });

console.log(rows[0]); // { species: 'California', count: 7 }
console.log(csv.unparse(rows, { delimiter: '\t' }));
```

The package is experimental. Follow the [installation guide](quickstart.md)
for npm and local builds. For the single-file
browser import, see [Vite, Webpack and plain HTML](integration.md).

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
```

## Related projects

<a href="../index.html">C++ documentation</a> ·
<a href="../python/index.html">Python bindings</a> ·
[Source on GitHub](https://github.com/vincentlaucsb/csv-parser/tree/master/javascript)
