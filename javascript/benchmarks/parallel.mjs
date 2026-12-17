import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { readFileSync, writeFileSync } from 'node:fs';
import { cpus, totalmem } from 'node:os';
import { join } from 'node:path';
import { inChromium } from '../tests/chromium.mjs';

const mode = process.argv[2] || 'screen';
const screen = mode === 'screen';
const profile = mode === 'profile';
const compareSerial = mode === 'serial';
if (!['screen', 'parallel', 'profile', 'serial'].includes(mode)) throw Error('Unknown benchmark mode');
const baseline = process.env.BASELINE_DIST;
if (compareSerial && !baseline) throw Error('Set BASELINE_DIST to the saved pre-worker build');
const routes = { '/papa.js': 'node_modules/papaparse/papaparse.min.js' };
if (baseline) {
    for (const file of ['index.js', 'simd.mjs', 'simd.wasm', 'scalar.mjs', 'scalar.wasm'])
        routes['/original/' + file] = join(baseline, file);
}
if (!process.env.ONLY) {
    const python = process.env.PYTHON || 'python';
    execFileSync(python, ['benchmarks/fixtures.py'], { stdio: 'inherit' });
    if (!screen) execFileSync(python, ['../benchmarks/scripts/generate_8col_dataset.py', 'build/large.csv',
        '--profile', 'quoted', '--row-shape', 'wide', '--rows', '240000', '--force'], { stdio: 'inherit' });
}
const datasets = {
    quoted: 'build/quoted.csv', unicode: 'build/unicode.csv',
    payroll: process.env.PAYROLL || '../tests/data/real_data/2015_StateDepartment.csv',
};
if (!screen) datasets.large = 'build/large.csv';
await inChromium(async (page, browser) => {
    page.on('console', m => console.log(m.text()));
    page.on('pageerror', e => console.log(e.message));
    const report = { mode, date: new Date(), browser, node: process.version, cpu: cpus()[0].model,
        cores: cpus().length, totalmem: totalmem(), papa: JSON.parse(readFileSync('node_modules/papaparse/package.json')).version, results: [] };
    for (const [name, path] of Object.entries(datasets)) {
        if (process.env.ONLY && name !== process.env.ONLY) continue;
        if (compareSerial && name !== 'quoted') continue;
        for (const typed of !screen && !compareSerial && ['quoted', 'payroll'].includes(name) ? [false, true] : [false]) {
            await page.reload();
            await page.setContent('<input type="file">');
            await page.locator('input').setInputFiles(path);
            await page.addScriptTag({ url: '/papa.js' });
            const result = await page.evaluate(async ({ screen, profile, compareSerial, typed, baseline }) => {
                const start = performance.now();
                const { createCSV } = await import('/index.js');
                const { Pool } = await import('/pool.js');
                const file = document.querySelector('input').files[0];
                const dynamicTyping = typed ? 'papaparse' : false;
                // The internal Pool consumes the resolved mask (Papa = 1).
                const config = { dynamicTyping: Number(typed), header: false, quote: 34, delimiter: 44 };
                const serial = await createCSV();
                const initialization = performance.now() - start;
                const reference = serial.parse(await file.arrayBuffer(), { dynamicTyping });
                const check = (rows, key) => {
                    if (!rows) throw Error('Fallback in ' + key);
                    if (key.startsWith('papa') && rows.length === reference.length + 1 &&
                        rows.at(-1).length === 1 && rows.at(-1)[0] === (typed ? null : '')) rows.pop();
                    if (rows.length !== reference.length) throw Error(key + ' rows ' + rows.length + ' vs ' + reference.length);
                    for (let i = 0; i < rows.length; ++i) {
                        const a = rows[i], b = reference[i];
                        if (a.length !== b.length) throw Error(key + ' width ' + i);
                        for (let j = 0; j < a.length; ++j)
                            if (!Object.is(a[j], b[j]) && !(a[j] instanceof Date && b[j] instanceof Date && Object.is(+a[j], +b[j])))
                                throw Error(key + ' field ' + [i,j] + ': ' + String(a[j]).slice(0,60) + ' vs ' + String(b[j]).slice(0,60));
                    }
                };
                const papa = worker => new Promise((resolve, reject) => Papa.parse(file, {
                    worker, delimiter: ',', newline: '\r\n', dynamicTyping: typed, error: reject,
                    complete: ({ data, errors }) => errors.length ? reject(Error(JSON.stringify(errors[0]))) : resolve(data),
                }));
                const methods = { papa: () => papa(false), papaWorker: () => papa(true),
                    serial: () => serial.parse(file, { workers: 1, dynamicTyping }) };
                if (baseline) {
                    const previous = await (await import('/original/index.js')).createCSV();
                    methods.original = async () => previous.parse(await file.arrayBuffer(), { dynamicTyping: typed });
                }
                const pools = [];
                const original = Pool.prototype.parse;
                Pool.prototype.parse = async function (...args) {
                    const result = await original.apply(this, args);
                    if (!result) throw Error('Unexpected worker fallback');
                    return result;
                };
                for (const workers of screen ? [2, 4, 8] : [2, 4, 8, 12]) {
                    const csv = await createCSV();
                    pools.push(csv);
                    methods['w' + workers] = () => csv.parse(file, { workers, dynamicTyping });
                }
                if (screen) {
                    const clone = new Pool(true);
                    pools.push(clone);
                    methods.clone4 = () => clone.parse(file, config, 4);
                }
                const keys = compareSerial ? ['serial', 'original'] : profile ? [] : Object.keys(methods);
                const samples = {}, cold = {};
                for (const key of keys) {
                    samples[key] = [];
                    cold[key] = [];
                }
                for (let round = screen || compareSerial ? -2 : -5; round < (compareSerial ? 20 : screen ? 2 : 6); ++round) {
                    if (round < -2) for (const pool of pools) pool.dispose();
                    const order = round % 2 ? [...keys].reverse() : keys;
                    for (const key of order) {
                        const begin = performance.now();
                        const rows = await methods[key]();
                        const ms = performance.now() - begin;
                        if (round < -2 || (screen && round === -2)) cold[key].push(ms);
                        if (round >= 0) samples[key].push(ms);
                        check(rows, key);
                    }
                }
                for (const csv of pools) csv.dispose();
                if (compareSerial) return { bytes: file.size, rows: reference.length, samples };
                const trace = [];
                const diagnostic = new Pool(false, trace);
                const diagnosticWorkers = screen ? 4 : 8;
                check(await diagnostic.parse(file, config, diagnosticWorkers), 'diagnostic');
                const runs = [];
                for (let round = 0; round < (profile ? 5 : 1); ++round) {
                    trace.length = 0;
                    const t = performance.now();
                    const rows = await diagnostic.parse(file, config, diagnosticWorkers);
                    const elapsed = performance.now() - t;
                    check(rows, 'diagnostic');
                    if (profile) {
                        const totals = { elapsed, maxHeap: Math.max(...trace.map(x => x.heap)) };
                        for (const key of ['read', 'copy', 'scan', 'offsets', 'pack', 'dispatch', 'delivery',
                            'orderedWait', 'decode', 'construct', 'assembly', 'retries'])
                            totals[key] = trace.reduce((n, row) => n + row[key], 0);
                        runs.push(totals);
                    } else runs.push({ elapsed, trace });
                    if (!profile || round === 4) window.kept = rows;
                }
                diagnostic.dispose();
                return { bytes: file.size, rows: reference.length, initialization, diagnosticWorkers,
                    ...profile ? { runs } : { cold, samples, ...runs[0] } };
            }, { screen, profile, compareSerial, typed, baseline: Boolean(baseline) });
            if (!compareSerial) {
                // Only the diagnostic result is retained. Measure live JS heap separately
                // from worker WASM memory and from all timed invocations.
                const session = await page.context().newCDPSession(page);
                const heap = async () => {
                    await session.send('HeapProfiler.collectGarbage');
                    return (await session.send('Runtime.getHeapUsage')).usedSize;
                };
                const retained = await heap();
                await page.evaluate(() => { delete window.kept; });
                result.retainedJSBytes = retained - await heap();
                await session.detach();
            }
            console.log(name, typed, JSON.stringify(result.samples ?? result.runs.map(x => x.elapsed)));
            report.results.push({ name, typed, sha256: createHash('sha256').update(readFileSync(path)).digest('hex'), ...result });
            writeFileSync('build/' + mode + '.json', JSON.stringify(report, null, 2) + '\n');
        }
    }
}, 'dist', routes);
