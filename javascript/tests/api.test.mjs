import { test } from 'node:test';
import assert from 'node:assert/strict';
import Papa from 'papaparse';
import { createCSV } from 'quail-csv';
import { readSlice } from '../dist/engine.js';

const csv = await createCSV();

test('positioned reads tolerate short reads and reject premature EOF', async () => {
    const file = {
        size: 12,
        handle: { async read(buffer, offset, length, position) {
            const bytesRead = Math.min(3, length);
            buffer.fill(position, offset, offset + bytesRead);
            return { bytesRead };
        } },
    };
    assert.deepEqual([...new Uint8Array(await readSlice(file, 4, 9))], [4, 4, 4, 7, 7, 7, 10, 10]);
    file.handle.read = async () => ({ bytesRead: 0 });
    await assert.rejects(readSlice(file, 4, 9), /Unexpected EOF/);
});

test('File and Blob parsing in Node, async errors and reuse', async () => {
    const file = new File(['id,flag\r\n' + '42,true\r\n'.repeat(5000)], 'records.csv');
    const parsed = csv.parse(file, { workers: 4, header: true, dynamicTyping: true });
    assert.throws(() => csv.parse('x'), /busy/);
    assert.deepEqual((await parsed).at(-1), { id: 42, flag: true });
    assert.deepEqual(await csv.parse(new Blob()), []);
    for (const workers of [0, 33, 1.5, NaN, '2']) await assert.rejects(csv.parse(file, { workers }), RangeError);
    await assert.rejects(csv.parse(new Blob(['"open'])), SyntaxError);
    await assert.rejects(csv.parse(file, { unsupported: 1 }), TypeError);
    csv.dispose();
    assert.deepEqual(csv.parse('x'), [['x']]);
});

test('UTF-8, BOM, byte ranges, empty cells, embedded CRLF and literal quotes', () => {
    const input = '\ufeff"α","x😀""台北\r\né",,\r\n1,"",\ufeff,2';
    const bytes = new TextEncoder().encode(input);
    const expected = [['α', 'x😀"台北\r\né', '', ''], ['1', '', '\ufeff', '2']];
    const padded = Buffer.concat([Buffer.from('x'), bytes, Buffer.from('y')]);
    for (const source of [input, bytes, bytes.buffer, padded.subarray(1, -1)]) {
        assert.deepEqual(csv.parse(source), expected);
    }
    assert.deepEqual(csv.parse(''), []);
    assert.deepEqual(csv.parse('\r\n""\r1,2,\n'), [[''], [''], ['1', '2', '']]);
    assert.deepEqual(csv.parse('a\0b,\0'), [['a\0b', '\0']]);
});

test('differential dynamic typing and header semantics', () => {
    const values = [
        'TRUE', 'true', 'True', 'FALSE', 'false', 'False', ' true', 'TRUE ', '', ' ', 'null',
        '0', '-0', '-0.0', '-0e+32', '1.', '1.e2', '.1', '-.5', '+2', '0X10', '1,000',
        '1E-8', '1e', '01', '1e400', '-1e-999', '5e-324', 'Infinity', 'NaN', '1.2.3',
        '9007199254740991', '9007199254740992', '-9007199254740992', '-9007199254740991',
        '9007199254740991.5', '9007199254740991.49', '2.2250738585072014e-308',
        '\u00a0-2.3\u2028', '\t\n23\r', '１', '2025-12-03', '2025-02-29T15:00Z',
        '2025-19-39T29:00Z', '2025-20-01T12:00Z', '2025-01-01T10:59:00.123456+01:30',
        '2025-01-01T23:59:59-08:00', '2025-01-01T12:00', '2025-01-01T12:00z',
    ];
    const input = Papa.unparse([['true', '42'], ...values.map((v, i) => [v, values.at(-1 - i)])]);
    for (const dynamicTyping of [false, true]) for (const header of [false, true]) {
        const options = { header, dynamicTyping, delimiter: ',', newline: '\r\n' };
        const reference = Papa.parse(input, options);
        assert.deepEqual(reference.errors, []);
        const actual = csv.parse(input, { header, dynamicTyping: dynamicTyping ? 'papaparse' : false });
        // Older Node assertions consider two Invalid Dates unequal. Keep
        // checking both the Date type and its time value on every runtime.
        for (const rows of [actual, reference.data]) for (const row of rows) {
            for (const key of Object.keys(row)) {
                if (row[key] instanceof Date) row[key] = { milliseconds: row[key].getTime() };
            }
        }
        assert.deepEqual(actual, reference.data);
    }
});

test('typing sees the logical field after custom quotes are unescaped', () => {
    for (const quoteChar of ['1', '.']) {
        const rows = [[213, 1.25, 'field1.2']];
        const input = csv.unparse(rows, { quoteChar });
        for (const dynamicTyping of [true, 'papaparse', { number: true }])
            assert.deepEqual(csv.parse(input, { quoteChar, dynamicTyping }), rows);
    }
});

test('native defaults, overrides and fixed Papa mode remain independent', () => {
    const text = ' +2 ,0xFF,TrUe,2024-02-29,0012,0.5,  ,false,2024-02-30';
    const parse = dynamicTyping => csv.parse(text, { dynamicTyping })[0];
    const date = new Date('2024-02-29T00:00:00Z');
    for (const mode of [true, {}, { number: true }, { number: {} }])
        assert.deepEqual(parse(mode), [2, 255, true, date, 12, 0.5, null, false, '2024-02-30']);
    assert.deepEqual(parse(false), text.split(','));
    assert.deepEqual(parse('papaparse'), Papa.parse(text, { dynamicTyping: true, delimiter: ',' }).data[0]);
    assert.deepEqual(parse({ number: { hex: false, preserveLeadingZeros: true },
        boolean: false, date: false, empty: 'string' }),
        [2, '0xFF', 'TrUe', '2024-02-29', '0012', 0.5, '  ', 'false', '2024-02-30']);
    assert.deepEqual(parse({ number: false }),
        [' +2 ', '0xFF', true, date, '0012', '0.5', null, false, '2024-02-30']);
    assert.deepEqual(csv.parse(' -001 ,+001.5,00e2,-0.5,0X00FF,,0,  ', {
        dynamicTyping: { number: { preserveLeadingZeros: true }, empty: 'string' },
    }), [[' -001 ', '+001.5', '00e2', -0.5, 255, '', 0, '  ']]);
});

test('large integer conversions preserve exact text and signed magnitude', () => {
    const line = '9007199254740991,9007199254740992,-9007199254740993,  +123456789012345678901234 ,'+
        '-0x20000000000001,0xFFFFFFFFFFFFFFFFFFFFFFFF,0xG,1.25,東京';
    const parse = largeIntegers => csv.parse(line, { dynamicTyping: { number: { largeIntegers } } })[0];
    const raw = line.split(',');
    assert.deepEqual(parse(undefined), [Number.MAX_SAFE_INTEGER, ...raw.slice(1, 7), 1.25, '東京']);
    const exact = parse('bigint');
    assert.deepEqual(exact, [Number.MAX_SAFE_INTEGER, 9007199254740992n, -9007199254740993n,
        123456789012345678901234n, -9007199254740993n, 0xffffffffffffffffffffffffn, '0xG', 1.25, '東京']);
    assert.deepEqual(parse('number'), exact.map(x => typeof x === 'bigint' ? Number(x) : x));
    assert.deepEqual(csv.parse(csv.unparse([exact]), { dynamicTyping: { number: { largeIntegers: 'bigint' } } }), [exact]);
});

test('invalid typing policies fail before parsing', async () => {
    for (const dynamicTyping of [null, [], new Date(), 'Papa', { date: 1 }, { boolean: 'yes' },
        { preset: 'papaparse' }, { empty: null }, { number: [] }, { number: null }, { number: 'yes' },
        { number: { hex: 0 } }, { number: { preserveLZ: true } }, { number: { largeIntegers: 'float' } }]) {
        assert.throws(() => csv.parse('', { dynamicTyping }), TypeError);
        await assert.rejects(csv.parse(new Blob(), { dynamicTyping }), TypeError);
    }
});

test('header keys cannot change the object prototype', () => {
    const [row] = csv.parse('__proto__,constructor,toString\nx,y,z', { header: true });
    assert.equal(Object.getPrototypeOf(row), Object.prototype);
    assert.deepEqual(row, { ['__proto__']: 'x', constructor: 'y', toString: 'z' });
    assert.equal(csv.unparse([row]), '__proto__,constructor,toString\nx,y,z');
});

test('translate field boundaries at every SIMD alignment and across the scalar tail', () => {
    for (let n = 0; n < 32; n++) {
        const prefix = 'x'.repeat(n);
        for (const codepoint of ['é', '東', '🦔']) {
            const rows = [[prefix, '', codepoint, '', '7', 'e\u0301', codepoint.repeat(20), '']];
            const text = Papa.unparse(rows);
            assert.equal(csv.unparse(rows), text);
            assert.deepEqual(csv.parse(text), rows);
            assert.deepEqual(csv.parse(text, { dynamicTyping: 'papaparse' }),
                Papa.parse(text, { dynamicTyping: true, delimiter: ',' }).data);
            assert.deepEqual(csv.parse(prefix + codepoint + ',x'), [[prefix + codepoint, 'x']]);
        }
        // The combined text decodes successfully, but the delimiter split an emoji.
        const split = Uint8Array.from([...Array(n).fill(97), 0xf0, 0x9f, 44, 0xa6, 0x94, ...Array(16).fill(98)]);
        assert.throws(() => csv.parse(split), /UTF-8 field boundary/);
    }
});

test('bulk encoding keeps surrogate pairs inside fields and supports wide rows', () => {
    assert.equal(csv.unparse([['hi', '\ud800', '\udc00', '😭']]), 'hi,�,�,😭');
    const wide = Array.from({ length: 65540 }, (_, i) => String(i));
    assert.deepEqual(csv.parse(csv.unparse([wide])), [wide]);
});

test('differential round trip across two complete batches and a partial batch', () => {
    const cells = ['0', '-0', '三😀', 'a,b', '"one"', 'x""y', 'a\r\nb', '', 'FALSE', ''];
    const rows = Array.from({ length: 8193 }, (_, i) => [String(i), cells[i % 10], cells[(i * 7) % 10]]);
    const input = Papa.unparse(rows, { newline: '\n' });
    assert.equal(csv.unparse(rows), input);
    for (const dynamicTyping of [false, true]) {
        const expected = Papa.parse(input, { delimiter: ',', newline: '\n', dynamicTyping });
        assert.deepEqual(expected.errors, []);
        assert.deepEqual(csv.parse(input, { dynamicTyping: dynamicTyping ? 'papaparse' : false }), expected.data);
    }
});

test('custom dialects including overlapping separator and quote bytes', () => {
    const rows = [[';', '"', "'", 'a,b', '\t', '|', 'a\nb', '😀'], ['']];
    for (const delimiter of [',', ';', '"', '\t', '|']) {
        for (const quoteChar of ["'", '"', ',', '|']) {
            if (delimiter === quoteChar) continue;
            const opts = { delimiter, quoteChar };
            const text = csv.unparse(rows, opts);
            assert.deepEqual(csv.parse(text, opts), rows);
        }
    }
    assert.equal(csv.unparse([["a'b", 'a;b']], { delimiter: ';', quoteChar: "'" }), "'a''b';'a;b'");
});

test('records, quote escaping, dates and CSVWriter empty rows', () => {
    const records = [{ a: 'x"\ny', b: 1, c: true }, { b: null, a: 'é', c: new Date(0) }];
    const expected = Papa.unparse(records, { newline: '\n' });
    assert.equal(csv.unparse(records), expected);
    assert.equal(csv.unparse(records, { header: false }), expected.slice(6));
    assert.equal(csv.unparse([[''], ['a', undefined, null]]), '""\na,,');
    assert.equal(csv.unparse([]), '');
});

test('short-field quote checks stop at the exact field boundary', () => {
    for (const quoteChar of ['"', "'"]) {
        for (let length = 1; length <= 17; ++length) {
            const field = 'x'.repeat(length);
            const suffix = ',' + quoteChar + 'z'.repeat(16) + quoteChar;
            assert.deepEqual(csv.parse(field + suffix, { quoteChar }), [[field, 'z'.repeat(16)]]);
            for (const tail of ['', suffix])
                assert.throws(() => csv.parse(field + quoteChar + tail, { quoteChar }), SyntaxError);
        }
    }
});

test('reject malformed CSV, invalid UTF-8, incompatible options and row types, then recover', () => {
    for (const bad of ['"', '"bad', '"a"x"', 'a"b,c', '"abc""', 'ok\n"oops\nx']) {
        assert.throws(() => csv.parse(bad), SyntaxError);
    }
    for (const bad of [[0xff], [0xc3, 44, 0xa9]]) assert.throws(() => csv.parse(Uint8Array.from(bad)), TypeError);
    for (const config of [{ delimiter: '' }, { delimiter: '"' }, { quoteChar: 'é' },
        { delimiter: '||' }, { quoteChar: '\n' }, { header: 1 }, { dynamicTyping: 'native' }, { worker: true }])
        assert.throws(() => csv.parse('x', config), TypeError);
    assert.throws(() => csv.parse(null), TypeError);
    assert.throws(() => csv.parse('a,a\n1,2', { header: true }), /Duplicate/);
    assert.throws(() => csv.parse('a,b\n1', { header: true }), /column count/);
    for (const bad of [[{}, {}], [{ a: 1 }, { b: 2 }], [['a'], {}], [1], [[{}]], [[Symbol()]]])
        assert.throws(() => csv.unparse(bad), TypeError);
    assert.deepEqual(csv.parse('x,y'), [['x', 'y']]);
});

test('batch boundaries, dense tags and Unicode across 500k rows and memory growth', async () => {
    const blob = csv.toBlob([['original', '😀']]);
    const input = 'id,flag,note\r\n' + '12345,true,"東京""🚀\r\nvalue"\r\n'.repeat(500000);
    const rows = csv.parse(input, { header: true, dynamicTyping: true });
    assert.equal(rows.length, 500000);
    for (const i of [0, 4094, 4095, 4096, 8191, 499999])
        assert.deepEqual(rows[i], { id: 12345, flag: true, note: '東京"🚀\r\nvalue' });
    const many = rows.slice(0, 8192);
    many[4095].id = -5;
    assert.deepEqual(csv.parse(csv.unparse(many), { header: true, dynamicTyping: true }), many);
    const large = 'a'.repeat(2 ** 20) + '😀"';
    assert.deepEqual(csv.parse(csv.unparse([[large]])), [[large]]);
    assert.equal(await blob.text(), 'original,😀');
});

test('failed WASM input allocations release the instance for the next call', async t => {
    // Simulate a tight memory budget without exhausting the test runner.
    const limited = await createCSV();
    const large = 'x'.repeat(2 ** 21);
    const growth = t.mock.method(WebAssembly.Memory.prototype, 'grow', () => {
        throw new RangeError('memory limit');
    });
    assert.throws(() => limited.parse(large), RangeError);
    assert.throws(() => limited.unparse([[large]]), RangeError);
    await assert.rejects(limited.parse(new Blob([large.repeat(3)]), { workers: 1 }), RangeError);
    assert.ok(growth.mock.callCount() > 0);
    growth.mock.restore();
    assert.deepEqual(limited.parse(limited.unparse([['ready']])), [['ready']]);
    assert.equal(limited.parse(large)[0][0], large);
});

test('write lifetime, reentrancy, close, abort and recovery', async () => {
    let resolve;
    const wait = new Promise(r => { resolve = r; });
    const events = [];
    const stream = {
        async write(bytes) {
            await wait;
            events.push(new TextDecoder().decode(bytes));
        },
        async close() { events.push('closed'); },
        async abort() { events.push('aborted'); },
    };
    const file = { async createWritable() { return stream; } };
    const task = csv.writeTo(file, [['a,b', '😁']]);
    assert.throws(() => csv.unparse([[2]]), /busy/);
    assert.throws(() => csv.parse('2'), /busy/);
    await assert.rejects(csv.writeTo(file, []), /busy/);
    resolve();
    await task;
    stream.write = async () => { throw Error('disk full'); };
    await assert.rejects(csv.writeTo(file, [[1]]), /disk full/);
    assert.deepEqual(events, ['"a,b",😁', 'closed', 'aborted']);
    assert.throws(() => csv.unparse([{ get a() { return csv.parse('x'); } }]), /busy/);
    assert.equal(csv.unparse([[42]]), '42');
});
