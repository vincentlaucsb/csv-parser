# Workers and memory

Only asynchronous file reads use a worker pool. A text string, Buffer or
typed array is always parsed on the calling thread. Pass a File or Blob
to `parse`, or a local Node.js path to `parseFile`.

## Automatic selection

The engine uses the reported logical CPU count and input size in decimal MB.
These defaults come from [measurements on one machine](benchmarks.md).

| Input | Browser | Node.js |
| --- | --- | --- |
| Under 16 MB or fewer than 4 CPUs | Serial | Serial |
| 16 MB or more, 4–7 CPUs | 4 workers | 4 workers |
| 16 to under 64 MB, 8+ CPUs | 4 workers | 8 workers |
| 64 MB or more, 8+ CPUs | 8 workers | 8 workers |

```js
const rows = await csv.parse(file);                 // automatic
const limited = await csv.parse(file, { workers: 2 });
const serial = await csv.parse(file, { workers: 1 });
csv.dispose();
```

A count from 1 to 32 overrides the default. Tiny files may use fewer
workers, with at least 16 KiB per slice. Missing workers or a worker
startup failure trigger a serial retry. Syntax errors still surface.

## Reuse an engine

Each instance handles one operation at a time. Calls that overlap with a
read or write fail with a busy error. Wait for the operation or create a
second instance, accounting for the combined worker count.

Workers start lazily and stay available for subsequent files. Idle Node
workers allow the process to exit. `dispose()` releases the pool without
cancelling the import. A later read can start a fresh pool.

## Plan for memory

Workers read slices and recheck record boundaries, including quoted
newlines. A very long record may require a larger slice. Serial reads
load the entire input. Both paths construct the complete result in
JavaScript memory, which can still occupy the calling thread.

There is no streaming iterator. Quail reserves up to three bytes per UTF-16
code unit for a string input. Passing UTF-8 bytes avoids that reservation.
A single input buffer must fit below 2 GiB, and the parser needs room for
its own data too. Measure peak memory with your actual row shape before
increasing concurrency.

`dispose()` releases workers. To let the runtime reclaim the main WebAssembly
heap after an unusually large job, drop the last reference to the instance.

Just want to browse a file or fix a few cells? The <a href="../web-viewer/">web viewer</a>
uses the C++ indexed editor to read rows as you scroll.
