import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { readFileSync, writeFileSync } from 'node:fs';
import { cpus } from 'node:os';
import { inChromium } from '../tests/chromium.mjs';

const sizes = [256, 4096, 16384];
const fixtures = ['unicode', 'clean', 'quoted'];
const files = { '/papa.js': 'node_modules/papaparse/papaparse.min.js' };
execFileSync(process.env.PYTHON || 'python', ['benchmarks/fixtures.py'], { stdio: 'inherit' });
for (const name of fixtures) files['/' + name + '.csv'] = 'build/' + name + '.csv';
for (const size of sizes) {
    const dir = size === 4096 ? 'dist' : 'build/rows-' + size;
    for (const asset of ['index.js', 'engine.js', 'pool.js', 'simd.mjs', 'simd.wasm'])
        files['/' + size + '/' + asset] = dir + '/' + asset;
}

await inChromium(async (page, browser) => {
    const report = { date: new Date(), browser, cpu: cpus()[0].model, results: [] };
    for (const name of fixtures) {
        await page.reload();
        await page.addScriptTag({ url: '/papa.js' });
        const result = await page.evaluate(async ({ name, sizes }) => {
            const input = (await (await fetch('/' + name + '.csv')).text()).replace(/\r?\n$/, '');
            const encoder = new TextEncoder();
            const bytes = encoder.encode(input);
            const decoder = new TextDecoder('utf-8', { fatal: true, ignoreBOM: true });
            const reference = Papa.parse(input, { newline: '\r\n', delimiter: ',' });
            if (reference.errors.length) throw Error(reference.errors[0].message);
            const rows = reference.data;
            const cases = [];
            for (const size of sizes) {
                const csv = await (await import('/' + size + '/index.js')).createCSV();
                // Replay the packed text and UTF-16 field ends independently of scanning.
                const batches = [];
                for (let first = 0; first < rows.length; first += size) {
                    const group = rows.slice(first, first + size);
                    const fields = group.flat();
                    const widths = Uint32Array.from(group, row => row.length);
                    let units = 0;
                    const ends = Uint32Array.from(fields, s => units += s.length);
                    const data = encoder.encode(fields.join(''));
                    batches.push({ data, text: decoder.decode(data), ends, widths });
                }
                const decode = () => batches.map(batch => decoder.decode(batch.data));
                function extract() {
                    const result = [];
                    for (const { text, widths, ends } of batches) {
                        let start = 0, field = 0;
                        for (const width of widths) {
                            const row = new Array(width);
                            for (let i = 0; i < width; ++i) {
                                const end = ends[field++];
                                row[i] = text.slice(start, end);
                                start = end;
                            }
                            result.push(row);
                        }
                    }
                    return result;
                }
                cases.push({ size, batches, decode, extract,
                    stringInput: () => csv.parse(input), byteInput: () => csv.parse(bytes) });
            }

            // Each size appears twice in each position, with every pair in both orders.
            const orders = [[0,1,2], [2,1,0], [1,2,0], [0,2,1], [2,0,1], [1,0,2]];
            const samples = {};
            for (const op of ['stringInput', 'byteInput', 'decode', 'extract']) {
                const times = samples[op] = Object.fromEntries(sizes.map(size => [size, []]));
                for (let round = -2; round < 6; round++) {
                    for (const index of orders[(round + 6) % 6]) {
                        const variant = cases[index];
                        const fn = variant[op];
                        const start = performance.now();
                        const output = fn();
                        const ms = performance.now() - start;
                        if (round >= 0) times[variant.size].push(ms);
                        if (op === 'decode') {
                            if (output.length !== variant.batches.length ||
                                output.some((s, i) => s !== variant.batches[i].text)) throw Error('Decode mismatch');
                        } else {
                            if (output.length !== rows.length) throw Error('Row count mismatch');
                            for (let i = 0; i < rows.length; ++i) {
                                if (output[i].length !== rows[i].length) throw Error('Width mismatch');
                                for (let j = 0; j < rows[i].length; ++j)
                                    if (output[i][j] !== rows[i][j]) throw Error('Mismatch at ' + [i, j]);
                            }
                        }
                    }
                }
            }
            return { name, rows: rows.length, samples };
        }, { name, sizes });
        result.sha256 = createHash('sha256').update(readFileSync(files['/' + name + '.csv'])).digest('hex');
        report.results.push(result);
        writeFileSync('build/decode.json', JSON.stringify(report, null, 2) + '\n');
        console.log(name, 'median milliseconds');
        console.table(Object.fromEntries(Object.entries(result.samples).map(([op, times]) =>
            [op, Object.fromEntries(sizes.map(size => {
                const values = times[size].toSorted((a, b) => a - b);
                return [size, ((values[2] + values[3]) / 2).toFixed(2)];
            }))])));
    }
}, 'dist', files);
