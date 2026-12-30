import assert from 'node:assert/strict';
import { chromium, firefox, webkit } from 'playwright';
import { inBrowser } from './chromium.mjs';

export const testFiles = {
    '/records.mjs': new URL('./records.mjs', import.meta.url),
    '/workers.mjs': new URL('./workers.mjs', import.meta.url),
};

export async function forceScalarWorker(route) {
    const response = await route.fetch();
    await route.fulfill({ response, body: 'WebAssembly.validate = () => false;\n' + await response.text() });
}

async function compareBinaries() {
    const { createCSV } = await import('/index.js');
    const { seededRows } = await import('/records.mjs');
    const { checkRows } = await import('/workers.mjs');
    const exact = { number: { preserveLeadingZeros: true, largeIntegers: 'bigint' } };
    const day = new Date('2024-02-29T00:00:00Z');
    const big = '9007199254740993';
    const cases = [
        [1701, ',', '"', true, [7, 255, day, big]],
        [1702, '\t', '"', 'papaparse', [7, '0xFF', '2024-02-29', big]],
        [1703, ';', "'", exact, ['007', 255, day, BigInt(big)]],
    ];
    const header = ['\ufeff東京', '__proto__', '001', '🦔'];
    const record = values => Object.fromEntries(header.map((key, i) => [key, values[i]]));
    const simd = new Map();
    const NativeWorker = Worker;
    for (const scalar of [false, true]) {
        if (scalar) WebAssembly.validate = () => false;
        const csv = await createCSV();
        const replies = new Set();
        window.Worker = class extends NativeWorker {
            constructor(url, options) {
                // Workers have their own feature probe, independent of the page.
                super(scalar ? url + '?scalar' : url, options);
                this.addEventListener('message', ({ data }) => {
                    if (data.batches?.length) replies.add(this);
                });
            }
        };
        try {
            for (const [seed, delimiter, quoteChar, dynamicTyping, first] of cases) {
                const label = (scalar ? 'scalar' : 'SIMD') + ' seed ' + seed;
                const dialect = { delimiter, quoteChar };
                const options = { ...dialect, header: true, dynamicTyping };
                const rows = [header, ['007', '0xFF', '2024-02-29', big], ['-0', 'true', '', day.toISOString()],
                    ...seededRows(seed, 4097, dialect)];
                const text = csv.unparse(rows, dialect);
                checkRows(csv.parse(text, dialect), rows, label + ' strings');
                const bytes = new TextEncoder().encode('\ufeff' + text);
                const typed = csv.parse(bytes, options);
                checkRows(typed.slice(0, 2), [record(first), record([-0, true, null, day])], label + ' types');
                if (scalar) {
                    if (simd.get(seed).text !== text) throw Error(label + ' writer differs from SIMD');
                    checkRows(typed, simd.get(seed).typed, label + ' vs SIMD');
                } else simd.set(seed, { text, typed });

                const blob = csv.toBlob(rows, dialect);
                if (await blob.text() !== text) throw Error(label + ' Blob differs from unparse');
                checkRows(await csv.parse(blob, { ...options, workers: 1 }), typed, label + ' serial Blob');
                const file = new File(['\ufeff', blob], 'records.csv');
                file.arrayBuffer = () => { throw Error(label + ' fell back to a full file read'); };
                replies.clear();
                checkRows(await csv.parse(file, { ...options, workers: 2 }), typed, label + ' workers');
                if (replies.size !== 2) throw Error(label + ' expected two worker replies');
            }
        } finally {
            csv.dispose();
        }
    }
}

export async function checkRuntime(page, version) {
    const binaries = [];
    const observe = response => {
        if (response.url().endsWith('.wasm')) binaries.push(new URL(response.url()).pathname);
    };
    page.on('response', observe);
    await page.route('**/worker.js?scalar', forceScalarWorker);
    await page.evaluate(compareBinaries);
    await page.unroute('**/worker.js?scalar', forceScalarWorker);
    page.off('response', observe);
    // Each binary loads once on the page and once in each worker.
    assert.deepEqual(binaries, [...Array(3).fill('/simd.wasm'), ...Array(3).fill('/scalar.wasm')]);
    console.log(page.context().browser().browserType().name(), version, 'seeded SIMD and scalar comparisons passed');
}

if (import.meta.main) {
    const engines = { chromium, firefox, webkit };
    const requested = process.argv.slice(2);
    for (const name of requested.length ? requested : Object.keys(engines)) {
        assert.ok(Object.hasOwn(engines, name), 'Unknown browser ' + name);
        await inBrowser(engines[name], checkRuntime, 'dist', testFiles);
    }
}
