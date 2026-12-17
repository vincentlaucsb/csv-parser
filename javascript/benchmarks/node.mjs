import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { openAsBlob, readFileSync, writeFileSync } from 'node:fs';
import { readFile } from 'node:fs/promises';
import { availableParallelism, cpus, totalmem } from 'node:os';
import { parse as parseCSV } from 'csv-parse/sync';
import { parseFile } from 'fast-csv';
import Papa from 'papaparse';
import { createCSV } from 'quail-csv';
import { Pool } from '../dist/pool.js';

const blobScreen = process.argv.includes('--blob-screen');
const screen = blobScreen || process.argv.includes('--screen');
const datasets = {
    clean: 'build/clean.csv', quoted: 'build/quoted.csv', unicode: 'build/unicode.csv',
    payroll: process.env.PAYROLL || '../tests/data/real_data/2015_StateDepartment.csv',
    wide: 'build/large.csv',
};
if (!process.argv.includes('--reuse')) {
    const python = process.env.PYTHON || 'python';
    execFileSync(python, ['benchmarks/fixtures.py'], { stdio: 'inherit' });
    execFileSync(python, ['../benchmarks/scripts/generate_8col_dataset.py', datasets.wide,
        '--profile', 'quoted', '--row-shape', 'wide', '--rows', '240000', '--force'], { stdio: 'inherit' });
}
const report = { date: new Date(), node: process.version, platform: process.platform, cpu: cpus()[0].model,
    cores: availableParallelism(), memory: totalmem(), screen, blobScreen, gc: !!global.gc,
    dependencies: JSON.parse(readFileSync('package.json')).devDependencies, results: [] };

// Track actual dispatch separately so a broken worker cannot benchmark the serial fallback.
const parse = Pool.prototype.parse;
let dispatched;
Pool.prototype.parse = async function (file, config, count) {
    dispatched = count;
    const result = await parse.call(this, file, config, count);
    if (!result) throw Error('Unexpected fallback with ' + count + ' workers');
    return result;
};

function fastCSV(path) {
    return new Promise((resolve, reject) => {
        const rows = [];
        parseFile(path, { headers: false }).on('data', row => rows.push(row))
            .on('error', reject).on('end', () => resolve(rows));
    });
}
function verify(rows, expected, key, typed) {
    if (key === 'papa' && rows.length === expected.length + 1 &&
        rows.at(-1).length === 1 && rows.at(-1)[0] === (typed ? null : '')) rows.pop();
    if (rows.length !== expected.length) throw Error(key + ' row count ' + rows.length + '/' + expected.length);
    for (let i = 0; i < rows.length; ++i) {
        const a = rows[i], b = expected[i];
        if (a.length !== b.length) throw Error(key + ' width at ' + i);
        for (let j = 0; j < a.length; ++j) {
            if (!Object.is(a[j], b[j]) && !(a[j] instanceof Date && b[j] instanceof Date && Object.is(+a[j], +b[j])))
                throw Error(key + ' mismatch at ' + [i, j] + ' ' + JSON.stringify([a[j], b[j]]));
        }
    }
}

async function run(name, path, typed) {
    const start = performance.now();
    const engine = await createCSV();
    const init = performance.now() - start;
    const config = { dynamicTyping: typed ? 'papaparse' : false };
    const expected = engine.parse(await readFile(path), config);
    const engines = new Map();
    const methods = {
        serial: async () => engine.parse(await readFile(path), config),
        ...blobScreen
            ? { blob1: async () => engine.parse(await openAsBlob(path), { ...config, workers: 1 }) }
            : { file1: () => engine.parseFile(path, { ...config, workers: 1 }) },
    };
    if (!screen) {
        const blob = await createCSV();
        methods.blob = async () => blob.parse(await openAsBlob(path), config);
        engines.set('blob', blob);
        methods.papa = async () => {
            const result = Papa.parse(await readFile(path, 'utf8'), { dynamicTyping: typed, delimiter: ',', newline: '\r\n' });
            if (result.errors.length) throw Error(JSON.stringify(result.errors[0]));
            return result.data;
        };
        if (!typed) {
            methods.csvParse = async () => parseCSV(await readFile(path));
            methods.fastCSV = () => fastCSV(path);
        }
    }
    const counts = screen ? [2, 4, 8, 12] : [undefined];
    for (const workers of counts) {
        const key = workers ? 'w' + workers : 'auto';
        const csv = await createCSV();
        engines.set(key, csv);
        methods[key] = blobScreen ? async () => csv.parse(await openAsBlob(path), { ...config, workers })
            : () => csv.parseFile(path, { ...config, workers });
    }

    const samples = {}, cold = {}, workers = {};
    const keys = Object.keys(methods);
    for (const key of keys) {
        samples[key] = [];
        cold[key] = [];
    }
    async function measure(key, out) {
        global.gc?.();
        dispatched = 1;
        const start = performance.now();
        const rows = await methods[key]();
        const ms = performance.now() - start;
        if (key.startsWith('w') && dispatched !== +key.slice(1)) throw Error('Missing workers');
        workers[key] = dispatched;
        out?.[key].push(ms);
        verify(rows, expected, key, typed);
    }

    try {
        const fresh = keys.filter(key => engines.has(key) || ['serial', 'file1', 'blob1'].includes(key));
        for (let i = 0; i < (screen ? 1 : 3); ++i) {
            for (const csv of engines.values()) csv.dispose();
            for (const key of i % 2 ? [...fresh].reverse() : fresh) await measure(key, cold);
        }
        for (let i = screen ? -1 : -2; i < (screen ? 3 : 6); ++i) {
            for (const key of i % 2 ? [...keys].reverse() : keys) await measure(key, i >= 0 ? samples : null);
        }
    } finally {
        for (const csv of engines.values()) csv.dispose();
        engine.dispose();
    }
    const bytes = readFileSync(path);
    const median = a => {
        const sorted = a.toSorted((a, b) => a - b);
        return ((sorted[(a.length - 1) >> 1] + sorted[a.length >> 1]) / 2).toFixed(1);
    };
    console.log(name, typed ? 'typed' : 'plain', Object.entries(samples).map(([k,v]) => k + '=' + median(v)).join(' '));
    return { name, typed, bytes: bytes.length, rows: expected.length, sha256: createHash('sha256').update(bytes).digest('hex'),
        init, workers, cold, samples };
}

for (const [name, path] of Object.entries(datasets)) {
    if (process.env.ONLY && process.env.ONLY !== name) continue;
    for (const typed of name === 'payroll' ? [false, true] : [false]) {
        report.results.push(await run(name, path, typed));
        writeFileSync(blobScreen ? 'build/node-blob-screen.json' : screen ? 'build/node-screen.json' : 'build/node.json', JSON.stringify(report, null, 2) + '\n');
    }
}
