function check(ok, reason) {
    if (!ok) throw Error(reason);
}

// Compare before Playwright serializes the rows. It can drop __proto__
// keys and turn invalid dates into the Unix epoch.
export function checkRows(rows, expected, source = 'workers') {
    const equal = (left, right) => Object.is(left, right) ||
        (left instanceof Date && right instanceof Date && Object.is(+left, +right));
    check(rows.length === expected.length, source + ' row count ' + rows.length + '/' + expected.length);
    for (let i = 0; i < rows.length; ++i) {
        const actual = rows[i], reference = expected[i];
        const keys = Object.keys(reference);
        check(Array.isArray(actual) === Array.isArray(reference) &&
            Object.keys(actual).length === keys.length, source + ' row shape at ' + i);
        for (const key of keys)
            check(Object.hasOwn(actual, key) && equal(actual[key], reference[key]), source + ' field ' + [i, key]);
    }
}

// This function runs in the browser, including when testing an installed tarball.
export async function testWorkers() {
    const { createCSV } = await import('/index.js');
    const NativeWorker = Worker;
    let created = 0, closed = 0, repairs = 0;
    window.Worker = class extends NativeWorker {
        constructor(...args) { super(...args); created++; }
        postMessage(job) {
            if (job.exact && job.from) ++repairs;
            super.postMessage(job);
        }
        terminate() { closed++; super.terminate(); }
    };
    const csv = await createCSV();
    const bytes = text => new TextEncoder().encode(text);
    async function compare(text, options = {}, workers = 2) {
        const expected = csv.parse(bytes(text), options);
        const file = new File([text], 'sample.csv');
        // A hidden serial fallback would otherwise make these comparisons trivial.
        file.arrayBuffer = () => { throw Error('Unexpected full file read'); };
        const rows = await csv.parse(file, { ...options, workers });
        checkRows(rows, expected);
    }
    // Two equal 65536-byte slices. Place the cut inside each token and
    // repeat at the far end of the 4096-byte lookahead.
    for (const offset of [65536, 69632]) {
        for (const [prefix, token, split, suffix] of [
            ['"', '""', 1, 'more",ok\r\n'], ['x,', '\r\n', 1, '\r\n,\r\n'],
            ['"', '😀', 2, '\r\n次",\r\n'], ['a,', '東', 1, ',\r\n'],
            ['"', '\r\n', 1, 'not a record\nx",42,\n'], ['"', '",', 1, ',\n'],
        ]) {
            const left = prefix + 'a'.repeat(offset - split - prefix.length) + token + suffix;
            await compare(left + 'b'.repeat(131072 - bytes(left).length - 1) + ',');
        }
    }
    check(created === 2, 'pool was not reused');
    await compare('\ufeff,null,001,1,' + 'z'.repeat(42000) + '\r\nx,y,w,v,u\r\n',
        { header: true, dynamicTyping: true });
    for (const dynamicTyping of ['papaparse', { number: { largeIntegers: 'bigint', preserveLeadingZeros: true } }]) {
        await compare('001,TRUE,when,big,code\n' +
            '007,TrUe,2024-01-01,9007199254740993,0x1f\n'.repeat(10000), { header: true, dynamicTyping });
    }
    await compare('\ufeff__proto__;n;when;flag;empty\r\n' +
        "'東京''\n😀';-0;2024-19-39T29:59Z;TRUE;\r\n".repeat(8000),
        { header: true, dynamicTyping: true, delimiter: ';', quoteChar: "'" });
    await compare('1,TRUE,2024-01-01T00:00Z\n' + '12,TRUE,2024-01-01T00:00Z\n'.repeat(2000),
        { header: true, dynamicTyping: true });
    await compare('0,,\r\n\r\n1,"a""b",\n'.repeat(7500) + '2,,', { dynamicTyping: true });
    await compare('x,0\n"' + 'a,\n'.repeat(24000) + '",1\n' + 'q,2\n'.repeat(10000));
    check(repairs > 0, 'expected a speculative retry');
    await compare('"' + 'q'.repeat(3200000) + '\r\n""中",end\nnext,2', {}, 4);
    const unique = Array.from({ length: 500001 }, (_, i) => i + ',東京😀,row-' + (2 * i + 1) + '\n');
    await compare('a,b,c\n' + unique.join(''), { header: true, dynamicTyping: true }, 4);
    unique.length = 0;
    csv.dispose();
    const before = created;
    const auto = new Blob(['first,last\n', ('a,'.padEnd(1023, 'z') + '\n').repeat(16000)]);
    if (navigator.hardwareConcurrency >= 4) {
        auto.arrayBuffer = () => { throw Error('expected automatic worker parsing'); };
        check((await csv.parse(auto)).length === 16001 && created > before, 'automatic activation');
    }
    csv.dispose();
    const after = created;
    await csv.parse(new Blob(['x,y\n'.repeat(50000)]));
    check(after === created, 'unexpected workers for small file');
    for (const [text, header, type] of [
        ['a,b\n' + '1,2\n'.repeat(10000) + '"open', false, SyntaxError],
        ['"open\n' + '1,2\n'.repeat(10000), false, SyntaxError],
        ['a,b\n' + '1,2\n'.repeat(10000) + '3', true, SyntaxError],
        ['a,a\n' + '1,2\n'.repeat(10000), true, SyntaxError],
        ['a,b\n' + '1,2\n'.repeat(10000) + 'bad"quote', false, SyntaxError],
        [new Uint8Array([...bytes('a,b\n'.repeat(10000)), 0xc3, 44, 0xa9]), false, TypeError],
    ]) {
        let failure;
        try { await csv.parse(new Blob([text]), { workers: 2, header }); }
        catch (error) { failure = error; }
        check(failure instanceof type, 'incorrect error ' + failure);
        check(created === closed, 'leaked workers after failure');
    }
    await compare('x,"\ufeff😀"\r\n'.repeat(5000));
    csv.dispose();
    csv.dispose();
    check(closed === created, 'pool not disposed');
    const input = new Blob(['1,2\n'.repeat(10000)]);
    for (const replacement of [undefined, class { constructor() { throw Error('blocked'); } },
        class { postMessage() { queueMicrotask(() => this.onerror(new Event('error'))); } terminate() {} },
        class { postMessage() { queueMicrotask(() => this.onmessage({ data: { failed: true } })); } terminate() {} }]) {
        window.Worker = replacement;
        check((await csv.parse(input, { workers: 2 })).length === 10000, 'unavailable worker fallback');
    }
    window.Worker = NativeWorker;
    const pending = csv.parse(input, { workers: 2 });
    csv.dispose();
    check((await pending).length === 10000, 'dispose during pending read');
    return { created, closed, repairs };
}
