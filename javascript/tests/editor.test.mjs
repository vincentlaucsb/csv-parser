import assert from 'node:assert/strict';
import { test } from 'node:test';
import { openDocument, openDataFrame } from 'quail-csv/editor';

test('the original factory is an alias of openDocument', () => {
    assert.equal(openDataFrame, openDocument);
});

const decode = bytes => new TextDecoder('utf-8', {ignoreBOM: true}).decode(bytes);

test('polling a save yields without allowing calls into suspended WASM', async () => {
    const text = 'id,note\r\n' + '007,"hello,\n東京"\r\n'.repeat(500000) + '8,last';
    const input = new TextEncoder().encode(text);
    const doc = await openDocument(input);
    try {
        assert.equal(doc.indexedBytes, 0);
        assert.equal(doc.sourceBytes, input.length);
        doc.advance(1);
        const start = doc.indexedBytes;
        assert.ok(start > 0 && start < input.length);
        assert.equal(doc.availableRows, 1);
        const preparing = doc.prepareSaveAsync();
        assert.deepEqual(doc.saveProgress, {
            phase: 'indexing', unit: 'bytes', completed: start, total: input.length,
        });
        assert.throws(() => doc.prepareSave(), /in progress/);
        assert.throws(() => doc.setCell(0, 0, 'wrong'), /in progress/);
        await assert.rejects(doc.prepareSaveAsync(), /in progress/);
        const sparse = await preparing;
        assert.equal(doc.saveProgress, undefined);
        assert.deepEqual(sparse.bytes, input);
        assert.equal(sparse.finish(true), true);
        assert.equal(doc.indexedBytes, input.length);
        doc.insertColumn(1, 'state', 'pending');
        const polls = [];
        const timer = setInterval(() => {
            if (doc.saveProgress) polls.push(doc.saveProgress);
        }, 1);
        let saved;
        try {
            saved = await doc.prepareSaveAsync();
        } finally { clearInterval(timer); }
        const writes = polls.filter(p => p.phase === 'writing');
        assert.ok(writes.some(p => p.completed > 0 && p.completed < p.total));
        assert.ok(writes.every((p, i) => p.unit === 'rows' && p.total === 500001 &&
            (!i || p.completed >= writes[i - 1].completed)));
        assert.ok(polls.some(p => p.phase === 'reindexing' && p.unit === 'bytes' && p.total === saved.bytes.length));
        assert.equal(doc.saveProgress, undefined);
        doc.setCell(0, 0, 'newer');
        assert.equal(saved.finish(true), false);
        assert.equal(doc.sourceBytes, input.length);
        assert.deepEqual(doc.readRows(0, 1), [['newer', 'pending', 'hello,\n東京']]);
    } finally { doc.dispose(); }
});

test('empty, discarded and disposed asynchronous saves leave no active progress', async () => {
    const doc = await openDocument('a,b\n');
    const save = await doc.prepareSaveAsync();
    assert.equal(decode(save.bytes), 'a,b\n');
    assert.equal(save.finish(false), false);
    assert.equal(doc.saveProgress, undefined);
    const closing = doc.prepareSaveAsync();
    doc.dispose();
    await assert.rejects(closing, /closed/);
    assert.equal(doc.saveProgress, undefined);
});

test('reads the requested prefix and preserves clean source bytes', async () => {
    const source = '\ufeffid,note\r\n' + '0007,"line 1\nline 2,字"\r\n'.repeat(5000) + '9,tail,more';
    const frame = await openDocument(new TextEncoder().encode(source));
    try {
        assert.deepEqual(frame.readRows(0, 1), [['0007', 'line 1\nline 2,字']]);
        assert.equal(frame.availableRows, 1);
        assert.equal(frame.complete, false);
        frame.advance(3);
        assert.equal(frame.availableRows, 4);
        assert.equal(frame.nRows(), 5001);
        assert.equal(frame.complete, true);
        assert.equal(frame.columns.length, 3);
        assert.equal(decode(frame.toUint8Array()), source);
    } finally { frame.dispose(); }
    assert.throws(() => frame.readRows(0, 1), /closed/);
    frame.dispose();
});

test('a prepared save cannot erase intervening edits or acknowledge a different snapshot', async () => {
    const frame = await openDocument('name,age\nAlice,30\nBob,25\n');
    try {
        frame.insertColumn(1, 'status', 'Pending');
        frame.setCell(1, 1, 'Approved');
        const stale = frame.prepareSave();
        assert.equal(decode(stale.bytes), 'name,status,age\nAlice,Pending,30\nBob,Approved,25\n');
        frame.setCell(0, 1, '');
        assert.equal(stale.finish(true), false);
        frame.insertRow(1, ['Eve', 'New', '9']);
        frame.moveRow(1, 2);
        frame.swapRows(0, 1);
        frame.deleteRow(2);
        frame.renameColumn(1, 'state');
        frame.deleteColumn(2);
        assert.deepEqual(frame.columns, ['name', 'state']);
        const failed = frame.prepareSave();
        assert.equal(failed.finish(false), false);
        const replaced = frame.prepareSave();
        const current = frame.prepareSave();
        assert.deepEqual(frame.toUint8Array(), current.bytes);
        assert.equal(replaced.finish(true), false);
        assert.equal(current.finish(true), true);
        assert.equal(current.finish(true), false);
        assert.deepEqual(frame.readRows(0, 2), [['Bob', 'Approved'], ['Alice', '']]);
        frame.setCell(1, 1, 'A,"B"');
        const again = frame.prepareSave();
        assert.equal(again.finish(true), true);
        assert.equal(decode(frame.toUint8Array()), 'name,state\nBob,Approved\nAlice,"A,""B"""\n');
    } finally { frame.dispose(); }
});

test('headerless TSV, isolated documents, error recovery and retained page bytes', async () => {
    const input = new TextEncoder().encode('007\t東京\n001\ttext\n').buffer;
    const frame = await openDocument(input, {header: false, delimiter: '\t'});
    const second = await openDocument('other\n123\n');
    try {
        const first = frame.readRows(0, 1);
        assert.throws(() => frame.readRows(-1, 1), RangeError);
        assert.throws(() => frame.readRows(0, 2 ** 32), RangeError);
        assert.throws(() => frame.setCell(0, 1, 3), TypeError);
        assert.throws(() => frame.setCell(0, 99, 'bad'), /range|bounds/i);
        assert.throws(() => frame.insertRow(0, ['short']), /count|width/i);
        frame.setCell(0, 1, 'x\0😀');
        assert.deepEqual(first, [['007', '東京']]);
        assert.deepEqual(frame.readRows(0, 1), [['007', 'x\0😀']]);
        assert.deepEqual(second.readRows(0, 1), [['123']]);
        assert.equal(decode(frame.toUint8Array()), '007\tx\0😀\n001\ttext\n');
    } finally { frame.dispose(); second.dispose(); }
});
