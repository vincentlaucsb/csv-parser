import assert from 'node:assert/strict';
import { test } from 'node:test';
import { Worker } from 'node:worker_threads';
import { createCSV } from 'quail-csv';
import { seededRows } from './records.mjs';

async function reader(t) {
    const csv = await createCSV();
    t.after(() => csv.dispose());
    const send = t.mock.method(Worker.prototype, 'postMessage');
    async function read(file, options, workers) {
        send.mock.resetCalls();
        const guarded = file.slice();
        // A worker can start successfully and still trigger a serial retry.
        if (workers > 1) guarded.arrayBuffer = () => assert.fail('Unexpected whole-file read');
        try {
            return await csv.parse(guarded, { ...options, workers });
        } finally {
            const active = new Set(send.mock.calls.map(call => call.this));
            assert.equal(active.size, workers === 1 ? 0 : workers);
        }
    }
    return { csv, read };
}

function boundaryFile(csv, seed, dialect) {
    const { delimiter, quoteChar } = dialect;
    const size = 65536;
    let text = '\ufeff' + ['001', '__proto__', 'flag', 'note'].join(delimiter) + '\r\n';
    function block(index) {
        text += csv.unparse(seededRows(seed + index, 1100, dialect), dialect) + '\r\n';
        text += [index, '9007199254740993', 'TRUE', ''].join(delimiter);
    }
    function padTo(offset, suffix) {
        text += 'x'.repeat(offset - Buffer.byteLength(text)) + suffix;
    }

    // With four slices, the first cut splits a doubled quote and the
    // 4 KiB overlap ends halfway through the four-byte character.
    block(0);
    text += quoteChar;
    padTo(size - 1, quoteChar.repeat(2));
    padTo(size + 4096 - 2, '😀' + quoteChar + '\r\n');
    // Split CRLF once between records and once inside a quoted field.
    block(1);
    padTo(2 * size - 1, '\r\n');
    block(2);
    text += quoteChar;
    padTo(3 * size - 1, '\r\n');
    padTo(3 * size + 4096 - 1, quoteChar + '\r\n');
    block(3);
    padTo(4 * size, '');
    return new Blob([text]);
}

const exact = { number: { largeIntegers: 'bigint', preserveLeadingZeros: true } };
for (const [seed, delimiter, quoteChar] of [[0x58abc, ',', '"'], [0x9a903, '\t', "'"]]) {
    test(`serial and repeated worker reads agree at byte cuts (seed ${seed})`, async t => {
        const { csv, read } = await reader(t);
        const file = boundaryFile(csv, seed, { delimiter, quoteChar });
        const cases = [];
        for (const [header, dynamicTyping] of [[false, false], [true, true], [false, 'papaparse'], [true, exact]]) {
            const options = { delimiter, quoteChar, header, dynamicTyping };
            const expected = await read(file, options, 1);
            assert.equal(expected.length, header ? 4404 : 4405);
            cases.push({ options, expected });
        }
        // Rerun all four policies after the pool has seen the other settings.
        for (const workers of [2, 4, 4]) for (const { options, expected } of cases) {
            const actual = await read(file, options, workers);
            const context = `${workers} workers, ${JSON.stringify(options)}`;
            assert.equal(actual.length, expected.length, context);
            for (let i = 0; i < actual.length; ++i)
                assert.deepEqual(actual[i], expected[i], `row ${i}, ${context}`);
        }
    });
}

test('serial and worker reads reject the same bad tails and recover on the next file', async t => {
    const { csv, read } = await reader(t);
    const file = boundaryFile(csv, 0x12905, { delimiter: ',', quoteChar: '"' });
    const options = { header: true, dynamicTyping: exact };
    const expected = await read(file, options, 1);
    for (const [tail, category] of [
        ['1,2,3,"open', SyntaxError],
        ['1,2,3', SyntaxError],
        [new Blob(['1,2,', Uint8Array.of(0xc3, 44, 0xa9)]), TypeError],
    ]) {
        const bad = new Blob([file, '\r\n', tail]);
        for (const workers of [1, 4]) await assert.rejects(read(bad, options, workers), category);
        assert.deepEqual(await read(file, options, 4), expected);
    }
});
