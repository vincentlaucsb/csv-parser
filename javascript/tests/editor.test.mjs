import assert from 'node:assert/strict';
import { test } from 'node:test';
import { openDocument, openDataFrame } from 'quail-csv/editor';

test('the original factory is an alias of openDocument', () => {
    assert.equal(openDataFrame, openDocument);
});

const decode = bytes => new TextDecoder('utf-8', {ignoreBOM: true}).decode(bytes);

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
