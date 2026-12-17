# TypeScript API

The package exports the `createCSV` function and its TypeScript types.
`createCSV(): Promise<CSV>` initializes one engine. The methods below
belong to the returned `CSV` instance.

## Reading

| Call | Input | Return |
| --- | --- | --- |
| `parse(input, options?)` | `Input` | Rows |
| `parse(blob, options?)` | `Blob` or `File` | Promise of rows |
| `parseFile(path, options?)` | Node.js `string` or `URL` | Promise of rows |

`Input` is `string | Uint8Array | ArrayBuffer`. The result depends on the
literal options. Preserve literal types with `as const` when sharing settings.

```ts
import { createCSV, type Value } from 'quail-csv';

const csv = await createCSV();
const input = 'id,active\n007,true';
const raw: string[][] = csv.parse(input);
const named: Record<string, string>[] = csv.parse(input, { header: true });
const settings = { header: true, dynamicTyping: true } as const;
const typed: Record<string, Value>[] = csv.parse(input, settings);
const asyncRows: Promise<string[][]> = csv.parse(new Blob([input]));
```

`Value` is `string | number | bigint | boolean | Date | null`. If the compiler
cannot determine whether `header` is enabled, handle both possible row
shapes.

## Options

| Option | Default | Applies to |
| --- | --- | --- |
| `delimiter` | comma | All reads and writes |
| `quoteChar` | double quote | All reads and writes |
| `header` | false on read, true for object writes | Record keys and header output |
| `dynamicTyping` | false | Reads only. Choose `true`, `'papaparse'` or [custom rules](typing.md). |
| `workers` | automatic | File and Blob reads only |

`WriteOptions` contains the first three options. `ParseOptions` adds
`dynamicTyping`. Its exported type is `DynamicTyping`, which accepts a
boolean, `'papaparse'` or `DynamicTypingOptions` with nested `NumberOptions`.
`FileOptions` adds `workers`, an integer from 1 to 32.
Both syntax characters must be single, distinct ASCII characters other
than NUL, CR and LF.

## Writing and cleanup

| Method | Result |
| --- | --- |
| `unparse(rows, options?)` | CSV text as a `string` |
| `toBlob(rows, options?)` | UTF-8 `Blob` |
| `writeTo(file, rows, options?)` | `Promise<void>` |
| `dispose()` | Releases workers and returns `void` |

`Rows` accepts readonly arrays of row arrays or records. Each cell may
be a `Value` or `undefined`. A `WritableFile` supplies `createWritable()`
returning a promise for a stream with `write`, `close` and `abort`.
See [writing examples](io.md).

## Errors

Synchronous calls throw. Await asynchronous calls inside the same
`try` block to handle rejected promises.

- `SyntaxError` covers malformed quotes, duplicate headers and inconsistent
  widths in object mode.
- `TypeError` covers unsupported inputs, options and inconsistent record keys.
- `RangeError` covers invalid worker counts and WASM allocation limits.
- File I/O errors propagate to the caller. A changed Node.js file or an
  overlapping operation also raises an error.
