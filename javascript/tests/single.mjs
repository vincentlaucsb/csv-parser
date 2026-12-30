import assert from 'node:assert/strict';
import { mkdirSync, readdirSync, writeFileSync } from 'node:fs';
import { resolve } from 'node:path';
import { build } from 'vite';
import webpack from 'webpack';
import { createCSV } from 'quail-csv/single';
import { inChromium } from './chromium.mjs';

const csv = await createCSV();
const input = '007,9007199254740993,true\n'.repeat(5000);
const options = { workers: 2, dynamicTyping: { number: { largeIntegers: 'bigint', preserveLeadingZeros: true } } };
const root = resolve('build/single-test');
mkdirSync(root, { recursive: true });
writeFileSync(root + '/input.csv', input);
assert.deepEqual((await csv.parseFile(root + '/input.csv', options)).at(-1), ['007', 9007199254740993n, true]);
csv.dispose();

// An existing app only needs the package import, even for parallel reads.
const entry = root + '/main.js';
writeFileSync(entry, `import { createCSV } from 'quail-csv';
    import { createCSV as standalone } from 'quail-csv/single';
    if (createCSV !== standalone) throw Error('Expected both browser imports to share one module');
    const csv = await createCSV();
    window.count = csv.parse('city,count\\nTucson,7', {header: true, dynamicTyping: true})[0].count;
    window.createCSV = createCSV;`);
writeFileSync(root + '/index.html', '<script type="module" src="./main.js"></script>');
await build({ root, configFile: false, build: { outDir: 'vite', emptyOutDir: true } });
await new Promise((done, fail) => webpack({
    mode: 'production', entry, output: { path: root + '/webpack', filename: 'main.js', clean: true },
}, (error, stats) => error || stats.hasErrors() ? fail(error ?? Error(stats.toString())) : done()));
const files = { '/plain.js': 'dist/single.js' };
for (const tool of ['vite', 'webpack']) {
    const dir = root + '/' + tool;
    const js = readdirSync(dir, { recursive: true }).filter(name => /\.(m?js|wasm)$/.test(name));
    assert.equal(js.length, 1);
    files['/' + tool + '.js'] = resolve(dir, js[0]);
}

await inChromium(async page => {
    for (const url of Object.keys(files)) {
        for (const scalar of [false, true]) {
            await page.reload();
            const requests = [];
            const record = request => {
                const url = new URL(request.url());
                if (url.protocol !== 'blob:') requests.push(url.pathname);
            };
            page.on('request', record);
            const result = await page.evaluate(async ({ url, scalar, input, options }) => {
                if (scalar) WebAssembly.validate = () => false;
                let replies = 0;
                window.Worker = class extends Worker {
                    constructor(...args) {
                        super(...args);
                        this.addEventListener('message', e => { if (e.data.batches) replies++; });
                    }
                };
                const module = await import(url);
                if (!module.createCSV) {
                    for (let i = 0; i < 100 && !window.createCSV; i++)
                        await new Promise(resolve => setTimeout(resolve, 20));
                    if (window.count !== 7) throw Error('Failed to run bundled example');
                }
                const csv = await (module.createCSV ?? window.createCSV)();
                const rows = await csv.parse(new Blob([input]), options);
                csv.dispose();
                return [rows.length, rows.at(-1), replies];
            }, { url, scalar, input, options });
            page.off('request', record);
            assert.deepEqual(requests, [url]);
            assert.deepEqual(result, [5000, ['007', 9007199254740993n, true], 2]);
        }
        console.log(url, 'standalone import and workers passed');
    }
}, 'dist', files);
