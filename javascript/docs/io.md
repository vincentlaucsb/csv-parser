# Reading and writing

## Read text and bytes

Use `parse` with a string, a `Uint8Array` (including a Node Buffer), or an
`ArrayBuffer`. Byte input must be UTF-8. Only the selected range of a typed
array is read.

```js
const rows = csv.parse('name;note\r\nA;"one; two"', {
    delimiter: ';', header: true
});
// [{ name: 'A', note: 'one; two' }]
```

A single leading UTF-8 BOM is stripped. CR, LF and CRLF all separate records.
A final newline adds no row. Empty input produces `[]`, while a blank line
produces one empty field. A quoted field can contain a newline or a delimiter.
Double the quote character to put a literal quote inside that field.

## Choose the row shape

The default is an array of arrays. Rows can have different widths.
With `header: true` the first row supplies object keys. Keys must be unique
and each subsequent row must have the same width. A header alone gives `[]`.

```js
const input = 'id,comment\n007,"Say ""hi"""';
csv.parse(input);                   // [['id', 'comment'], ['007', 'Say "hi"']]
csv.parse(input, { header: true }); // [{ id: '007', comment: 'Say "hi"' }]
```

To keep leading zeros, use [custom typing](typing.md) with
`number: { preserveLeadingZeros: true }` or leave typing off.

## Read files

In a browser pass the selected `File` or a `Blob` directly. This avoids
decoding the whole file to a string and encoding it again for WASM.

```js
const records = await csv.parse(file, { header: true });
```

In Node.js use a path or a `file:` URL. The engine closes the file even
after an error. It checks size and modification time, so avoid changing the
file during a read. These checks cannot guarantee a consistent snapshot.

```js
import { writeFile } from 'node:fs/promises';

const records = await csv.parseFile(new URL('./sales.csv', import.meta.url), {
    header: true
});
await writeFile('sales.tsv', csv.unparse(records, { delimiter: '\t' }));
```

## Write text or download a file

Pass arrays of arrays or plain objects with the same own enumerable string
keys. The first object's key order sets the column order. Object rows
include a header by default. Use `header: false` to omit it. Array rows
are written as supplied.

```js
const rows = [{ city: 'Paris, TX', count: 3 }];
csv.unparse(rows); // 'city,count\n"Paris, TX",3'

const link = document.createElement('a');
link.href = URL.createObjectURL(csv.toBlob(rows));
link.download = 'cities.csv';
link.click();
setTimeout(() => URL.revokeObjectURL(link.href), 1000);
```

The writer uses minimal quoting, LF between rows and no final newline.
It quotes a single empty field, and it protects a literal U+FEFF at
the start of the first field by quoting that field too.

```js
csv.unparse([]);     // ''    — no rows
csv.unparse([['']]); // '""'  — one empty cell
csv.unparse([[]]);   // TypeError — a row needs at least one field
```

Well-formed Unicode strings round-trip with typing off and the same
delimiter and quote character. UTF-8 encoding replaces unpaired UTF-16
surrogates with U+FFFD, including in header names.

Dates become ISO strings and bigints become decimal digits.
Both `null` and `undefined` become empty fields.
The Blob uses UTF-8 without a BOM and the MIME type `text/csv;charset=utf-8`.

## Save through a browser file handle

Where supported, request a handle from a click handler on a secure origin.
The writer opens, writes and closes the stream. On failure it attempts to
abort it. Await the write before reusing the instance.

```js
saveButton.onclick = async () => {
    const file = await window.showSaveFilePicker({ suggestedName: 'cities.csv' });
    await csv.writeTo(file, rows);
};
```
