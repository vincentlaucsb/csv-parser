import assert from 'node:assert/strict';
import test from 'node:test';
import { ScrollAxis } from '../web-viewer/scroll.js';

function createAxis(t, horizontal = false) {
    // The grid supplies logical dimensions and offsets through its two
    // observers. A DOM node isn't needed to exercise those in Node.
    const axis = new ScrollAxis({}, horizontal, 4);
    t.after(() => axis.clear());
    return axis;
}

test('small sheets use native pixel offsets, including partial cells', t => {
    const axis = createAxis(t);
    axis.resize(100, 38, 381);
    axis.scroll(37);
    assert.equal(axis.first, 0);
    assert.equal(axis.after, 11);
    axis.scroll(38);
    assert.equal(axis.first, 1);
    assert.equal(axis.after, 12);
    assert.deepEqual(axis.range(0), { start: 0, length: 16 });
    axis.reveal(99);
    assert.equal(axis.after, 100);
    assert.equal(axis.physical, 100 * 38 - 381);
    axis.resize(100, 38, 4000);
    assert.equal(axis.physical, 0);
    assert.equal(axis.travel, 0);
    assert.deepEqual(axis.range(4), { start: 0, length: 100 });
});

test('five million rows fit the scroll track without scaling wheel steps', t => {
    const axis = createAxis(t);
    axis.resize(5_000_000, 38, 380);
    assert.ok(axis.travel < axis.end);
    assert.ok(axis.virtualizer.options.count <= 4096);
    axis.scroll(axis.travel / 2);
    assert.equal(axis.first, 2_499_995);
    for (let i = 0; i < 100; i++) axis.scroll(axis.physical + 38);
    assert.equal(axis.first, 2_500_095);
    assert.equal(axis.offset + (axis.first - axis.start) * 38, axis.physical);
    axis.scroll(axis.travel);
    assert.equal(axis.after, 5_000_000);
    axis.scroll(axis.physical - 38);
    assert.equal(axis.after, 4_999_999);
    axis.scroll(0);
    assert.equal(axis.first, 0);
});

test('growing the index keeps the same rows on screen', t => {
    const axis = createAxis(t);
    axis.resize(200_000, 38, 500);
    axis.reveal(123_456);
    const position = axis.position;
    axis.resize(5_000_000, 38, 500);
    assert.equal(axis.position, position);
    assert.equal(axis.after, 123_457);
    const { start, length } = axis.range(12);
    assert.ok(length <= 46);
    assert.ok(axis.covered(start, length));
    axis.scroll(axis.physical + 380);
    assert.ok(axis.covered(start, length));
    axis.scroll(axis.physical + 380);
    assert.ok(!axis.covered(start, length));
});

test('TanStack keeps the correct columns across measurement windows and resizes', t => {
    const axis = createAxis(t, true);
    axis.resize(50_000, 164, 656);
    for (const column of [3071, 3072, 3073, 4200, 9999, 49_999, 0]) {
        axis.reveal(column);
        assert.ok(axis.items.some(item => item.index + axis.base === column));
        assert.ok(axis.items.length <= 12);
        assert.equal(axis.offset - axis.physical, axis.start * axis.size - axis.position);
    }
    axis.resize(26, 164, 1800);
    assert.equal(axis.items.length, 15);
    axis.resize(26, 200, 800);
    assert.equal(axis.items.length, 8);
    assert.equal(axis.items[1].start, 200);
});
