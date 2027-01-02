import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { openAsBlob } from 'node:fs';
import fs, { mkdtemp, rm, writeFile } from 'node:fs/promises';
import { availableParallelism, tmpdir } from 'node:os';
import { join } from 'node:path';
import { test } from 'node:test';
import { pathToFileURL } from 'node:url';
import { Worker } from 'node:worker_threads';
import { createCSV } from 'quail-csv';

async function fixture(t, text) {
    const dir = await mkdtemp(join(tmpdir(), 'csv-workers-'));
    const path = join(dir, 'input #1.csv');
    await writeFile(path, text);
    const csv = await createCSV();
    t.after(async () => {
        csv.dispose();
        await rm(dir, { recursive: true, force: true });
    });
    return { csv, path };
}

test('automatic worker selection, bounded transfers, reuse and serial override', async t => {
    const line = '1,"' + 'x'.repeat(1000) + '""😀",TRUE\r\n';
    const { csv, path } = await fixture(t, line.repeat(16000));
    const workers = new Set();
    const send = Worker.prototype.postMessage;
    let maxBytes = 0;
    t.mock.method(Worker.prototype, 'postMessage', function (job, transfer) {
        workers.add(this.threadId);
        maxBytes = Math.max(maxBytes, job.file.byteLength);
        return send.call(this, job, transfer);
    });
    const expected = await csv.parseFile(path, { workers: 1 });
    const pending = csv.parseFile(path, { workers: 2 });
    csv.dispose();
    assert.deepEqual(await pending, expected);
    assert.equal(workers.size, 0);
    assert.deepEqual(await csv.parseFile(pathToFileURL(path)), expected);
    const cores = availableParallelism();
    assert.equal(workers.size, cores < 4 ? 0 : cores < 8 ? 4 : 8);
    csv.dispose();
    workers.clear();
    for (const source of [new Blob([line.repeat(500)]), await openAsBlob(path)]) {
        assert.deepEqual(await csv.parse(source, { workers: 2 }), expected.slice(0, source.size / Buffer.byteLength(line)));
        assert.equal(workers.size, 2);
    }
    assert.ok(maxBytes > 0 && maxBytes <= 1_500_000 + 4097);
    assert.deepEqual(csv.parse('input.csv'), [['input.csv']]);
});

test('typing options are resolved before opening a file and survive worker reuse', async t => {
    const text = '007,when,id,flag,price\n' + '001,2024-02-29,9007199254740993,TrUe,1.25\n'.repeat(10000);
    const { csv, path } = await fixture(t, text);
    for (const workers of [1, 4]) {
        const numbers = { largeIntegers: 'bigint', preserveLeadingZeros: true };
        const pending = csv.parseFile(path, { workers, header: true, dynamicTyping: { number: numbers } });
        numbers.largeIntegers = 'number';
        assert.deepEqual((await pending).at(-1), {
            '007': '001', when: new Date('2024-02-29'), id: 9007199254740993n, flag: true, price: 1.25,
        });
        assert.deepEqual((await csv.parseFile(path, { workers, dynamicTyping: 'papaparse' })).at(-1),
            [1, '2024-02-29', '9007199254740993', 'TrUe', 1.25]);
    }
});

test('a BOM and oversized header retain distinct string keys on a worker retry', async t => {
    const long = 'z'.repeat(42000);
    const { csv, path } = await fixture(t, '\ufeff,null,001,1,' + long + '\r\nx,y,w,v,u\r\n');
    for (const dynamicTyping of [true, 'papaparse']) {
        const rows = await csv.parseFile(path, { workers: 2, header: true, dynamicTyping });
        assert.deepEqual(rows, [{ '': 'x', null: 'y', '001': 'w', '1': 'v', [long]: 'u' }]);
    }
});

test('typed headers, multiline recovery, large records and async errors', async t => {
    const text = '\ufeffid;note;flag;when\r\n' + Array.from({ length: 5000 }, (_, i) =>
        i + ";'東京''\r\n😀';TRUE;2024-01-01T00:00Z\r\n").join('') +
        "-0;'" + 'look,\n'.repeat(520000) + "';false;2024-19-39T29:59Z";
    const { csv, path } = await fixture(t, text);
    const options = { header: true, dynamicTyping: true, delimiter: ';', quoteChar: "'" };
    const rows = csv.parseFile(path, { ...options, workers: 2 });
    assert.throws(() => csv.parse('x'), /busy/);
    const result = await rows;
    assert.deepEqual(result, csv.parse(text, options));
    await assert.rejects(csv.parseFile(path + '.missing'), { code: 'ENOENT' });
    await assert.rejects(csv.parseFile(path, { workers: 0 }), RangeError);
    await writeFile(path, '1,2\n'.repeat(50000) + '"open');
    await assert.rejects(csv.parseFile(path, { workers: 2 }), SyntaxError);
    await writeFile(path, 'a,b\n1,😀');
    assert.deepEqual(await csv.parseFile(path), [['a', 'b'], ['1', '😀']]);
});

test('a worker exiting mid-slice triggers a serial retry and pool cleanup', async t => {
    const { csv, path } = await fixture(t, '1,2\n'.repeat(20000));
    const send = Worker.prototype.postMessage;
    let killed = false;
    t.mock.method(Worker.prototype, 'postMessage', function (...args) {
        if (!killed) {
            killed = true;
            void this.terminate();
        } else send.apply(this, args);
    });
    assert.equal((await csv.parseFile(path, { workers: 2 })).length, 20000);
    assert.ok(killed);
    assert.equal((await csv.parseFile(path, { workers: 2 })).length, 20000);
});

test('a failed worker transfer retries from byte zero even if the file cursor moved', async t => {
    const header = 'id,city\n';
    const { csv, path } = await fixture(t, header + '1,東京\n'.repeat(5000));
    // Concurrent positional reads can leave the cursor partway
    // through a file on Windows. Reproduce that state on any OS.
    const handle = await fs.open(path, 'r');
    await handle.read(new Uint8Array(header.length));
    t.mock.method(fs, 'open', async () => handle, { times: 1 });
    const send = t.mock.method(Worker.prototype, 'postMessage', () => { throw new Error('transfer failed'); });

    const rows = await csv.parseFile(path, { workers: 2, header: true });
    assert.ok(send.mock.callCount() > 0);
    assert.equal(rows.length, 5000);
    assert.deepEqual(rows[0], { id: '1', city: '東京' });
});

test('idle workers allow Node to exit without explicit disposal', () => {
    const child = spawnSync(process.execPath, ['--input-type=module', '-e', [
        'import { createCSV } from "quail-csv";',
        'const csv = await createCSV();',
        'const rows = await csv.parse(new Blob(["x,y\\n".repeat(20000)]), { workers: 2 });',
        'console.log(rows.length);',
    ].join('\n')], { encoding: 'utf8', timeout: 15000 });
    assert.equal(child.status, 0, child.error?.message || child.stderr);
    assert.equal(child.stdout.trim(), '20000');
});
