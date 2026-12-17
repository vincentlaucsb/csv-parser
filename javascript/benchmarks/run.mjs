import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { readFileSync, writeFileSync } from 'node:fs';
import { cpus, platform, release } from 'node:os';
import { join } from 'node:path';
import { assets, inChromium } from '../tests/chromium.mjs';

const materialize = process.argv.includes('--materialize');
const fromFiles = process.argv.includes('--files');
const baseline = process.env.BASELINE_DIST;
if (fromFiles && (materialize || baseline)) throw Error('Run --files separately with BASELINE_DIST unset');
if (materialize && !baseline) throw Error('Set BASELINE_DIST to a saved build directory');
execFileSync(process.env.PYTHON || 'python', ['benchmarks/fixtures.py', ...process.argv.slice(2)], { stdio: 'inherit' });
const datasets = {
    clean: 'build/clean.csv', quoted: 'build/quoted.csv', unicode: 'build/unicode.csv',
    mixed: 'build/mixed.csv', payroll: process.env.PAYROLL || '../tests/data/real_data/2015_StateDepartment.csv',
};
const files = { '/papa.js': 'node_modules/papaparse/papaparse.min.js' };
if (fromFiles) files['/files.js'] = 'benchmarks/files.mjs';
if (materialize) datasets.unique = 'build/unique.csv';
if (baseline) {
    for (const name of assets)
        files['/baseline/' + name] = join(baseline, name);
}
for (const [name, path] of Object.entries(datasets)) files['/' + name + '.csv'] = path;

await inChromium(async (page, browser) => {
    const report = {
        date: new Date(), browser, node: process.version, os: [platform(), release()], cpu: cpus()[0].model,
        emcc: execFileSync('emcc', ['--version'], { encoding: 'utf8' }).split(/\r?\n/)[0],
        papa: JSON.parse(readFileSync('node_modules/papaparse/package.json')).version, results: [],
    };
    for (const [name, path] of Object.entries(datasets)) {
        if (baseline && !materialize && name !== 'unicode' && name !== 'clean') continue;
        await page.reload();
        if (fromFiles) {
            await page.setContent('<input type="file">');
            await page.locator('input').setInputFiles(path);
        }
        await page.addScriptTag({ url: '/papa.js' });
        const result = await page.evaluate(async ({ name, compareBuilds, materialize, fromFiles }) => {
            const csv = await (await import('/index.js')).createCSV();
            const equal = (a, b) => Object.is(a, b) || a instanceof Date && b instanceof Date && Object.is(+a, +b);
            const verify = async (a, b) => {
                if (a instanceof FileSystemFileHandle) {
                    a = await a.getFile();
                    b = await b.getFile();
                }
                if (a instanceof Blob) {
                    a = await a.text();
                    b = await b.text();
                }
                if (typeof a === 'string') {
                    if (a !== b) throw new Error('Serialization mismatch on ' + name);
                    return;
                }
                if (a.length !== b.length) throw new Error('Row count mismatch');
                for (let i = 0; i < a.length; ++i) {
                    if (a[i].length !== b[i].length) throw new Error('Width mismatch at ' + i);
                    for (let j = 0; j < a[i].length; ++j)
                        if (!equal(a[i][j], b[i][j])) throw new Error('Mismatch at ' + [i, j]);
                }
            };
            if (fromFiles) {
                const { compareFile } = await import('/files.js');
                return compareFile(document.querySelector('input').files[0], name, csv, verify);
            }
            const previous = compareBuilds ? await (await import('/baseline/index.js')).createCSV() : null;
            const response = await fetch('/' + name + '.csv');
            const text = (await response.text()).replace(/\r?\n$/, '');
            const newline = text.includes('\r\n') ? '\r\n' : '\n';
            const parse = dynamicTyping => {
                const result = Papa.parse(text, { delimiter: ',', newline, dynamicTyping });
                if (result.errors.length) throw new Error(JSON.stringify(result.errors[0]));
                return result.data;
            };
            const samples = {};
            let count;
            async function compare(label, wasm, reference) {
                const other = previous ? 'previous' : 'papa';
                const times = samples[label] = { wasm: [], [other]: [] };
                for (let round = -2; round < 6; ++round) {
                    const pair = {};
                    for (const which of round % 2 ? [other, 'wasm'] : ['wasm', other]) {
                        const fn = which === 'wasm' ? wasm : reference;
                        const start = performance.now();
                        pair[which] = await fn();
                        const ms = performance.now() - start;
                        if (round >= 0) times[which].push(ms);
                    }
                    await verify(pair.wasm, pair[other]);
                    if (label === 'parse') count = pair.wasm.length;
                }
            }
            await compare('parse', () => csv.parse(text), () => previous ? previous.parse(text) : parse(false));
            if (materialize) {
                // Keep the input and warmed engines alive across the separate heap samples.
                window.parseForHeap = which => (which === 'wasm' ? csv : previous).parse(text);
                return { name, rows: count, samples };
            }
            await compare('typed', () => csv.parse(text, { dynamicTyping: 'papaparse' }),
                () => previous ? previous.parse(text, { dynamicTyping: true }) : parse(true));
            const rows = parse(false);
            const unparse = () => Papa.unparse(rows, { newline: '\n' });
            await compare('string', () => csv.unparse(rows), previous ? () => previous.unparse(rows) : unparse);
            await compare('blob', () => csv.toBlob(rows), previous ? () => previous.toBlob(rows)
                : () => new Blob([unparse()], { type: 'text/csv;charset=utf-8' }));
            if (name === 'quoted') {
                const dir = await navigator.storage.getDirectory();
                const a = await dir.getFileHandle('wasm.csv', { create: true });
                const b = await dir.getFileHandle('papa.csv', { create: true });
                await compare('file', async () => { await csv.writeTo(a, rows); return a; }, async () => {
                    const stream = await b.createWritable();
                    await stream.write(unparse());
                    await stream.close();
                    return b;
                });
            }
            return { name, rows: rows.length, samples };
        }, { name, compareBuilds: Boolean(baseline), materialize, fromFiles });
        if (materialize) result.retainedJSBytes = await retainedHeap(page);
        result.sha256 = createHash('sha256').update(readFileSync(path)).digest('hex');
        report.results.push(result);
        const output = fromFiles ? 'files' : materialize ? 'materialize' : baseline ? 'comparison' : 'results';
        writeFileSync('build/' + output + '.json', JSON.stringify(report, null, 2) + '\n');
        console.log(name, result.rows, result.samples);
    }
}, 'dist', files);

// Measure the retained JS result separately from timings, WASM memory and peak RSS.
async function retainedHeap(page) {
    const session = await page.context().newCDPSession(page);
    async function used() {
        await session.send('HeapProfiler.collectGarbage');
        return (await session.send('Runtime.getHeapUsage')).usedSize;
    }
    const retained = {};
    try {
        for (const which of ['previous', 'wasm']) {
            const before = await used();
            await page.evaluate(key => { window.kept = window.parseForHeap(key); }, which);
            retained[which] = (await used()) - before;
            await page.evaluate(() => { delete window.kept; });
        }
    } finally {
        await session.detach();
    }
    return retained;
}
