import assert from 'node:assert/strict';
import { inChromium } from './chromium.mjs';
import { checkRuntime, forceScalarWorker, testFiles } from './runtimes.mjs';

await inChromium(async (page, version) => {
    await checkRuntime(page, version);
    for (const scalar of [false, true]) {
        await page.reload();
        const request = page.waitForResponse(response => response.url().endsWith('.wasm'));
        const result = await page.evaluate(async scalar => {
            if (scalar) WebAssembly.validate = () => false;
            const { createCSV } = await import('/index.js');
            const csv = await createCSV();
            const input = '\ufeffid,note,flag\n' + '1,"🦔""東京",true\n'.repeat(4097);
            const rows = csv.parse(new TextEncoder().encode(input).buffer, { header: true, dynamicTyping: true });
            const blob = csv.toBlob(rows);
            const dir = await navigator.storage.getDirectory();
            const file = await dir.getFileHandle('report.csv', { create: true });
            await csv.writeTo(file, rows);
            csv.parse('extra,'.repeat(10000) + 'row');
            csv.unparse([['changed']]);
            const text = await blob.text();
            return [rows.length, rows.at(-1), blob.type, text === input.slice(1, -1),
                text === await (await file.getFile()).text()];
        }, scalar);
        assert.equal(new URL((await request).url()).pathname, scalar ? '/scalar.wasm' : '/simd.wasm');
        assert.deepEqual(result, [4097, { id: 1, note: '🦔"東京', flag: true }, 'text/csv;charset=utf-8', true, true]);
        console.log(scalar ? 'Scalar fallback passed' : 'SIMD passed');
    }
    await page.reload();
    const summary = await page.evaluate(async () => (await import('/workers.mjs')).testWorkers());
    console.log('Worker comparisons passed', summary);

    // Exercise a real failed worker WASM fetch, then reuse the same instance
    // with the SIMD feature probe disabled only inside workers.
    await page.evaluate(async () => { window.csv = await (await import('/index.js')).createCSV(); });
    let blocked = 0;
    await page.route('**/simd.wasm', route => { blocked++; return route.abort(); });
    const read = () => page.evaluate(async () => {
        const input = new File(['"x😀""z",42\r\n'.repeat(6000)], 'rows.csv');
        const rows = await window.csv.parse(input, { workers: 2, dynamicTyping: true });
        window.csv.dispose();
        return [rows.length, rows.at(-1)];
    });
    assert.deepEqual(await read(), [6000, ['x😀"z', 42]]);
    assert.ok(blocked);
    await page.unroute('**/simd.wasm');
    await page.route('**/worker.js', forceScalarWorker);
    const scalarRequest = page.waitForResponse(response => response.url().endsWith('/scalar.wasm'));
    assert.deepEqual(await read(), [6000, ['x😀"z', 42]]);
    assert.ok((await scalarRequest).ok());
    console.log('Worker asset failure and scalar worker passed');
}, process.argv[2], testFiles);
