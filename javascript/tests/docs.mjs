import assert from 'node:assert/strict';
import { readdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join, sep } from 'node:path';
import { fileURLToPath } from 'node:url';
import { inChromium } from './chromium.mjs';
import { checkViewer, checkOffline } from './viewer.mjs';

// Serve the built Pages subtree at the production prefix. An accidental
// root-relative import would otherwise work locally and fail on Pages.
const dir = fileURLToPath(new URL('../../docs/html/javascript/', import.meta.url));
const prefix = '/csv-parser/javascript/';
const files = Object.fromEntries(readdirSync(dir, { recursive: true })
    .filter(name => /\.(html|m?js|css|svg|webp|png|wasm|json)$/.test(name))
    .map(name => [prefix + name.split(sep).join('/'), join(dir, name)]));
const app = '/csv-parser/web-viewer/';
const viewer = join(dir, '../web-viewer');
for (const name of readdirSync(viewer)) files[app + name] = join(viewer, name);
files[app] = files[app + 'index.html'];

function median(times) {
    const samples = times.toSorted((a, b) => a - b);
    assert.equal(samples.length, 6);
    return ((samples[2] + samples[3]) / 2).toFixed(1);
}

await inChromium(async page => {
    const errors = [];
    page.on('pageerror', e => errors.push(e.message));
    page.on('response', r => { if (r.status() >= 400) errors.push(r.url()); });
    await page.goto(new URL(prefix + 'index.html', page.url()).href);
    assert.equal(await page.locator('h1').innerText(), 'Quail CSV');
    assert.ok(await page.locator('.quail-art img').evaluate(img => img.naturalWidth > 0));
    const viewerURL = await page.getByRole('link', { name: 'Open viewer' }).evaluate(link => link.href);
    assert.equal(viewerURL, new URL(app, page.url()).href);
    const race = page.locator('#file-race');
    await race.waitFor();
    const report = JSON.parse(readFileSync(new URL('../benchmarks/typing.json', import.meta.url)));
    assert.deepEqual(await race.locator('li span').allTextContents(),
        ['Papa Parse', 'Quail CSV · 1 thread', 'Quail CSV · 4 workers']);
    assert.equal(await race.locator('[name=file]').inputValue(), 'mixed');
    assert.equal(await race.locator('[name=runtime]').inputValue(), 'browser');
    for (const runtime of ['browser', 'node']) {
        await race.locator('[name=runtime]').selectOption(runtime);
        for (const dataset of report.results) {
            await race.locator('[name=file]').selectOption(dataset.name);
            const times = ['papaTyped', 'native1', 'native4'].map(key => median(dataset[runtime][key]) + ' ms');
            assert.deepEqual(await race.locator('li b').allTextContents(), times);
        }
    }
    const home = page.url();
    await page.goto(new URL('integration.html', home).href);
    const single = await page.locator('a[download="single.js"]').getAttribute('href');
    assert.equal(await page.evaluate(async url => {
        const csv = await (await import(new URL(url, location.href))).createCSV();
        return csv.parse('city,count\nTucson,7', { header: true, dynamicTyping: true })[0].count;
    }, single), 7);
    await page.goto(new URL('benchmarks.html', home).href);
    const memory = JSON.parse(readFileSync(new URL('../benchmarks/strings.json', import.meta.url)));
    for (const runtime of ['node', 'browser']) {
        const stringsInMemory = page.locator('#' + runtime + '-memory');
        const memorySvg = stringsInMemory.locator('div > svg');
        await memorySvg.waitFor();
        assert.equal(await memorySvg.locator('.bar').count(), 20);
        assert.deepEqual(await stringsInMemory.locator('tbody th').allTextContents(),
            ['Quail off', 'Papa off', 'Native', 'Compat', 'Papa on']);
        const medians = ['off', 'papaText', 'native', 'papaparse', 'papaTyped'].flatMap(key =>
            memory.results.map(dataset => median(dataset[runtime][key])));
        assert.deepEqual(await stringsInMemory.locator('tbody td').allTextContents(), medians);
        const panel = page.locator('#' + runtime + '-typed');
        const svg = panel.locator('div > svg');
        await svg.waitFor();
        assert.equal(await svg.locator('.bar').count(), 20);
        assert.deepEqual(await panel.locator('tbody th').allTextContents(),
            ['Native 1', 'Native 4', 'Compat 1', 'Compat 4', 'Papa Parse']);
        const strings = page.locator('#' + runtime + '-strings');
        await strings.locator('div > svg').waitFor();
        assert.equal(await strings.locator('.bar').count(), 12);
        if (process.argv.includes('--write-charts')) {
            for (const [name, chart] of [['typing', svg], ['strings', memorySvg]]) {
                const markup = await chart.evaluate(el => new XMLSerializer().serializeToString(el));
                writeFileSync(new URL('../benchmarks/' + name + '-' + runtime + '.svg', import.meta.url),
                    markup.replace(/svgplot-\d+/g, 'svgplot-1').replace(/[ \t]+$/gm, '').replace(/\n{3,}/g, '\n\n') + '\n');
            }
        }
    }
    assert.equal(await page.locator('.comparison select').count(), 0);
    await page.setViewportSize({ width: 375, height: 800 });
    await page.locator('#browser-strings .legend-label').first().waitFor({ state: 'detached' });
    assert.equal(await page.locator('.comparison .bar').count(), 104);
    assert.ok(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth));
    await page.goto(home);
    await race.waitFor();
    assert.ok(await race.evaluate(el => el.scrollWidth <= el.clientWidth));
    assert.ok(await page.locator('#csv-cases').evaluate(el => el.scrollWidth <= el.clientWidth));
    const wasm = page.waitForResponse(r => r.url().endsWith('.wasm'));
    await page.getByRole('link', { name: 'Open playground' }).click();
    assert.ok((await wasm).url().includes(prefix + '_static/'));
    const output = page.locator('#output');
    await output.getByText('Ojai, CA').waitFor();
    assert.match(await page.locator('#snippet').textContent(), /from 'quail-csv\/single'/);
    assert.equal(await output.locator('tbody tr').count(), 4);
    await page.selectOption('#example', 'cities');
    await output.getByText('Paris, TX').waitFor();
    await page.selectOption('#example', 'ids');
    await page.click('#formats >> text=JSON');
    const json = async () => JSON.parse(await output.innerText());
    assert.equal((await json())[0].zip, '02108');
    await page.selectOption('#typing', 'native');
    assert.equal((await json())[0].zip, 2108);
    await page.uncheck('#header');
    assert.deepEqual((await json())[1], [2108, 12, true]);
    await page.selectOption('#example', 'types');
    assert.equal((await json())[0].mask, 255);
    await page.selectOption('#typing', 'papaparse');
    assert.equal((await json())[0].mask, '0xFF');
    await page.selectOption('#typing', 'custom');
    await page.check('#zeros');
    await page.selectOption('#large', 'bigint');
    assert.match(await page.locator('#snippet').textContent(), /"number": \{[\s\S]+"largeIntegers": "bigint"/);
    assert.equal((await json())[0].code, '007');
    assert.equal((await json())[0].id, '9007199254740993');
    await page.click('#formats >> text=Table');
    await output.getByText('9007199254740993n').waitFor();
    await page.uncheck('#numbers');
    assert.ok(await page.isDisabled('#large'));
    await page.click('#formats >> text=JSON');
    await page.selectOption('#example', 'notes');
    assert.equal((await json())[0].note, 'First line\nSecond line');
    await page.click('#formats >> text=CSV output');
    assert.equal(await output.innerText(), await page.inputValue('#source'));
    await page.fill('#source', 'x;x\n1;2');
    await page.locator('#status.error').waitFor();
    assert.equal(await output.innerText(), '');
    await page.click('#reset');
    await page.click('#formats >> text=Table');
    await page.setInputFiles('#file', {
        name: 'example.tsv', mimeType: 'text/tab-separated-values',
        buffer: Buffer.from('id\tcity\r\n42\t<em>Montréal</em>\r\n43\t"a\r\nb"'),
    });
    await output.getByText('<em>Montréal</em>').waitFor();
    assert.equal(await output.locator('em').count(), 0);
    await page.click('#formats >> text=JSON');
    assert.equal((await json())[1].city, 'a\r\nb');
    await page.selectOption('#typing', 'off');
    assert.equal((await json())[1].city, 'a\r\nb');
    await page.fill('#source', 'id\tcity\n1\tKyoto');
    await output.getByText(/Kyoto/).waitFor();
    assert.deepEqual(await json(), [{ id: '1', city: 'Kyoto' }]);
    await page.click('#formats >> text=Table');
    await page.setInputFiles('#file', {
        name: 'big.csv', mimeType: 'text/csv', buffer: Buffer.alloc(256 * 1024 + 1),
    });
    await page.locator('#status.error').waitFor();
    assert.ok(await page.isDisabled('#copy'));
    assert.equal(await page.locator('#status a').evaluate(link => link.href), viewerURL);
    await page.click('#reset');
    await page.setViewportSize({ width: 375, height: 800 });
    assert.ok(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth));
    assert.ok(await output.evaluate(el => el.scrollWidth <= el.clientWidth));
    await page.addInitScript(() => { WebAssembly.validate = () => false; });
    const fallback = page.waitForResponse(r => r.url().endsWith('/scalar.wasm'));
    await page.reload();
    assert.ok((await fallback).ok());
    await output.getByText('Ojai, CA').waitFor();
    await page.goto(new URL('viewer.html', home).href);
    assert.equal(await page.getByRole('link', { name: 'Open Quail CSV' }).evaluate(link => link.href), viewerURL);
    // Exercise lazy loading and intercept the scalar worker before caching.
    const isolated = await page.context().browser().newContext({ serviceWorkers: 'block' });
    const sheet = await isolated.newPage();
    sheet.on('pageerror', error => errors.push(error.message));
    await checkViewer(sheet, viewerURL);
    await isolated.close();
    await checkOffline(page, viewerURL);
    assert.deepEqual(errors, []);
    console.log('JavaScript docs, playground and viewer passed');
}, join(dir, '_static'), files);
