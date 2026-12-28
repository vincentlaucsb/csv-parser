import assert from 'node:assert/strict';
import { testWorkers } from './workers.mjs';
import { inChromium } from './chromium.mjs';

await inChromium(async page => {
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
    console.log('Worker comparisons passed', await page.evaluate(testWorkers));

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
    await page.route('**/worker.js', async route => {
        const response = await route.fetch();
        await route.fulfill({ response, body: 'WebAssembly.validate = () => false;\n' + await response.text() });
    });
    const scalarRequest = page.waitForResponse(response => response.url().endsWith('/scalar.wasm'));
    assert.deepEqual(await read(), [6000, ['x😀"z', 42]]);
    assert.ok((await scalarRequest).ok());
    console.log('Worker asset failure and scalar worker passed');

    const edited = await page.evaluate(async () => {
        const code = `
            import { openDocument } from ${JSON.stringify(location.origin + '/editor.js')};
            onmessage = async event => {
                try {
                    const frame = await openDocument(event.data);
                    frame.readRows(0, 1);
                    const count = frame.availableRows;
                    frame.insertColumn(1, 'city', '東京');
                    frame.setCell(0, 1, 'Paris, TX');
                    const poll = new Promise(resolve => setTimeout(() => resolve(frame.saveProgress), 0));
                    const saving = frame.prepareSaveAsync();
                    const progress = await poll;
                    const save = await saving;
                    if (!save.finish(true) || frame.saveProgress) throw new Error('Save acknowledgment failed');
                    const bytes = save.bytes;
                    frame.dispose();
                    postMessage({ count, bytes, progress }, [bytes.buffer]);
                } catch (error) { postMessage({ error: String(error) }); }
            };`;
        const url = URL.createObjectURL(new Blob([code], {type: 'text/javascript'}));
        const worker = new Worker(url, {type: 'module'});
        try {
            return await new Promise((resolve, reject) => {
                worker.onerror = e => reject(new Error(e.message));
                worker.onmessage = ({data}) => data.error ? reject(new Error(data.error))
                    : resolve([data.count, new TextDecoder().decode(data.bytes), data.progress]);
                const input = new TextEncoder().encode('id\n007\n008\n');
                worker.postMessage(input.buffer, [input.buffer]);
            });
        } finally { worker.terminate(); URL.revokeObjectURL(url); }
    });
    assert.deepEqual(edited, [1, 'id,city\n007,"Paris, TX"\n008,東京\n',
        { phase: 'writing', unit: 'rows', completed: 0, total: 2 }]);
    console.log('Indexed editor in a module worker passed');
}, process.argv[2]);
