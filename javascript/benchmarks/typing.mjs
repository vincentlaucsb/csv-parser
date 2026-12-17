import { createHash } from 'node:crypto';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { availableParallelism, cpus, release } from 'node:os';
import { execFileSync } from 'node:child_process';
import { inChromium } from '../tests/chromium.mjs';

const datasets = {
    numeric: i => `${i + 100000},-${2 * i + 1},${i % 900}.125,${i % 100}.5e2`,
    mixed: i => `${i},${i % 2 === 0},${i % 3 ? i + ".5" : ""},"row, ${i}"`,
    timestamps: i => `${i},2025-03-12T01:30:00Z,2024-04-02T11:22:33.123Z`,
    text: i => `record-${i},"Coastal, west",sample-${2*i},nest`,
};
const hash = data => createHash('sha256').update(data).digest('hex');
const inMemory = process.argv.includes('--strings');
const output = inMemory ? 'strings.json' : 'typing.json';
const report = {
    input: inMemory ? 'string' : 'file',
    date: new Date(), node: process.version, os: process.platform + ' ' + release(),
    cpu: cpus()[0].model, cores: availableParallelism(), rows: 500000, warmups: 2, rounds: 6,
    papa: JSON.parse(readFileSync('node_modules/papaparse/package.json')).version,
    compiler: execFileSync('em++', ['--version'], { encoding: 'utf8' }).split(/\r?\n/)[0],
    simdSHA256: hash(readFileSync('dist/simd.wasm')), results: [],
};

// Playwright serializes this function. Keep the timed loop and result
// verification identical in Node and Chromium.
async function measure({ path, warmups, rounds, rows, inMemory }) {
    const browser = typeof document !== 'undefined';
    const { createCSV } = await import(browser ? '/index.js' : 'quail-csv');
    const { Pool } = await import(browser ? '/pool.js' : '../dist/pool.js');
    const papa = browser ? window.Papa : (await import('papaparse')).default;
    const file = browser ? document.querySelector('input').files[0] : null;
    const fs = browser ? null : await import('node:fs/promises');
    // Decode once outside the timers. Both parsers receive the same JS
    // string, including on the browser path where the input is a File.
    const input = inMemory ? (browser ? await file.text() : await fs.readFile(path, 'utf8')) : undefined;
    const engine = await createCSV();
    let dispatched;
    const parse = Pool.prototype.parse;
    Pool.prototype.parse = async function (...args) {
        dispatched = args[2];
        const result = await parse.apply(this, args);
        if (!result) throw Error('Unexpected serial fallback');
        return result;
    };
    function readPapa(dynamicTyping) {
        const options = { delimiter: ',', newline: '\r\n', dynamicTyping };
        const data = result => {
            if (result.errors.length) throw Error(JSON.stringify(result.errors[0]));
            return result.data;
        };
        if (inMemory) return data(papa.parse(input, options));
        if (!browser) return fs.readFile(path, 'utf8').then(text => data(papa.parse(text, options)));
        return new Promise((complete, error) => papa.parse(file, { ...options, complete, error })).then(data);
    }
    function verify(actual, expected) {
        if (actual.length !== rows || expected.length !== rows) throw Error('Wrong row count');
        for (let i = 0; i < rows; i++) {
            const a = actual[i], b = expected[i];
            if (a.length !== b.length) throw Error('Wrong width ' + i);
            for (let j = 0; j < b.length; j++) {
                const x = a[j], y = b[j];
                if (!(Object.is(x, y) || (x instanceof Date && y instanceof Date && +x === +y)))
                    throw Error('Cell mismatch ' + [i, j, x, y]);
            }
        }
    }

    const timings = {};
    try {
        for (const typed of [false, true]) {
            // Restrict fixtures to values with identical native and Papa
            // semantics. Differential tests cover intentional differences.
            const expected = await readPapa(typed);
            const methods = [{ key: typed ? 'papaTyped' : 'papaText', run: () => readPapa(typed) }];
            for (const mode of typed ? ['native', 'papaparse'] : ['off']) {
                const dynamicTyping = mode === 'papaparse' ? mode : typed;
                if (inMemory) {
                    methods.push({ key: mode, run: () => engine.parse(input, { dynamicTyping }) });
                    continue;
                }
                for (const workers of [1, 4]) {
                    const config = { workers, dynamicTyping };
                    methods.push({ key: mode + workers, workers,
                        run: () => browser ? engine.parse(file, config) : engine.parseFile(path, config) });
                }
            }
            for (const { key } of methods) timings[key] = [];
            for (let round = -warmups; round < rounds; round++) {
                for (const { key, workers, run } of round % 2 ? [...methods].reverse() : methods) {
                    dispatched = undefined;
                    const start = performance.now();
                    const result = inMemory ? run() : await run();
                    const ms = performance.now() - start;
                    if (dispatched !== (workers > 1 ? workers : undefined)) throw Error('Wrong dispatch ' + key);
                    verify(result, expected);
                    if (round >= 0) timings[key].push(ms);
                }
            }
        }
        return timings;
    } finally {
        engine.dispose();
        Pool.prototype.parse = parse;
    }
}

mkdirSync('build', { recursive: true });
await inChromium(async (page, version) => {
    report.chromium = version;
    for (const [name, row] of Object.entries(datasets)) {
        const path = 'build/typing-' + name + '.csv';
        const text = Array.from({ length: report.rows }, (_, i) => row(i)).join('\r\n');
        writeFileSync(path, text);
        const entry = { name, bytes: Buffer.byteLength(text), sha256: hash(text) };
        const args = { path, warmups: report.warmups, rounds: report.rounds, rows: report.rows, inMemory };
        console.log(name, 'Node');
        entry.node = await measure(args);
        await page.reload();
        await page.setContent('<input type="file">');
        await page.locator('input').setInputFiles(path);
        await page.addScriptTag({ url: '/papa.js' });
        console.log(name, 'Chromium');
        entry.browser = await page.evaluate(measure, args);
        report.results.push(entry);
        writeFileSync('build/' + output, JSON.stringify(report, null, 2) + '\n');
    }
}, 'dist', { '/papa.js': 'node_modules/papaparse/papaparse.min.js' });
writeFileSync('benchmarks/' + output, JSON.stringify(report, null, 2) + '\n');
