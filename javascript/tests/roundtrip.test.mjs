import assert from 'node:assert/strict';
import { test } from 'node:test';
import { createCSV } from 'quail-csv';
import { seededRows } from './records.mjs';

const csv = await createCSV();
const encoder = new TextEncoder();

async function roundTrip(rows, options, expected) {
    const text = csv.unparse(rows, options);
    if (expected !== undefined) assert.equal(text, expected);
    assert.deepEqual(csv.parse(text, options), rows);
    const bytes = encoder.encode(text);
    const blob = csv.toBlob(rows, options);
    assert.equal(blob.type, 'text/csv;charset=utf-8');
    assert.deepEqual(new Uint8Array(await blob.arrayBuffer()), bytes);
    assert.deepEqual(await csv.parse(blob, { ...options, workers: 1 }), rows);
    const chunks = [];
    await csv.writeTo({
        async createWritable() {
            return {
                async write(data) { chunks.push(data.slice()); },
                async close() {},
                async abort() { assert.fail('Unexpected abort'); },
            };
        },
    }, rows, options);
    assert.deepEqual(new Uint8Array(await new Blob(chunks).arrayBuffer()), bytes);
}

test('a leading U+FEFF in a field or header survives a round trip with or without a file BOM', async () => {
    for (const [delimiter, quoteChar] of [[',', '"'], [';', "'"], ['"', ',']]) {
        const options = { delimiter, quoteChar };
        const rows = [['\ufeff001', 'test'], ['\ufeff', '\ufeff']];
        const first = quoteChar + '\ufeff001' + quoteChar + delimiter + 'test';
        const expected = first + '\n\ufeff' + delimiter + '\ufeff';
        await roundTrip(rows, options, expected);
        assert.deepEqual(csv.parse('\ufeff' + expected, options), rows);
        assert.deepEqual(csv.parse('\ufeff\ufeff001', options), [['\ufeff001']]);

        const records = [{ '\ufeffid': '\ufeff001', name: 'test' }];
        const header = quoteChar + '\ufeffid' + quoteChar + delimiter + 'name';
        const text = header + '\n\ufeff001' + delimiter + 'test';
        await roundTrip(records, { ...options, header: true }, text);
        assert.equal(csv.unparse(records, { ...options, header: false }), first);

        const escaped = [['\ufeff' + delimiter + quoteChar]];
        const quoted = quoteChar + '\ufeff' + delimiter + quoteChar.repeat(3);
        await roundTrip(escaped, options, quoted);
    }
});

test('all writers reject a row without fields before opening a file', async () => {
    const error = { name: 'TypeError', message: /at least one field/ };
    const file = { async createWritable() { assert.fail('Unexpected file open'); } };
    for (const rows of [[[]], [['a'], [], ['b']], [...seededRows(42, 4096), []]]) {
        assert.throws(() => csv.unparse(rows), error);
        assert.throws(() => csv.toBlob(rows), error);
        await assert.rejects(csv.writeTo(file, rows), error);
    }
    await roundTrip([], {}, '');
    await roundTrip([['']], {}, '""');
});

for (const [seed, count, delimiter, quoteChar] of [
    [0x1234abcd, 4095, ',', '"'], [0x5eed, 4096, '\t', "'"], [0xc0ffee, 4097, '"', ','],
    [0xdeadbeef, 77, '|', '1'], [0xdecafbad, 93, ';', '"'], [0x100, 127, ' ', '.'],
]) {
    const options = { delimiter, quoteChar };
    test('ragged string rows ' + JSON.stringify({ seed, count, ...options }), async () => {
        const rows = seededRows(seed, count, options);
        for (let i = 0; i < count; ++i) rows[i].length = 1 + i % rows[i].length;
        if (count > 4096) rows[4096] = ['\ufeff東京🦔'];

        // Build an independent input with every field quoted and CRLF records.
        const text = rows.map(row => row.map(value =>
            quoteChar + value.replaceAll(quoteChar, quoteChar.repeat(2)) + quoteChar
        ).join(delimiter)).join('\r\n');
        assert.deepEqual(csv.parse(encoder.encode(text), options), rows);

        await roundTrip(rows, options);
    });
}
