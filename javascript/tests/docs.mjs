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

const npmChart = new URL('../benchmarks/typing-node.svg', import.meta.url);
files['/npm.svg'] = npmChart;

function serializeChart(source, forNpm) {
    const svg = source.cloneNode(true);
    if (forNpm) {
        // Keep the series colors from the live plot. Give the exported
        // labels and grid their own light canvas, independent of page CSS.
        const markers = source.querySelectorAll('rect');
        svg.querySelectorAll('rect').forEach((node, i) => {
            node.setAttribute('fill', getComputedStyle(markers[i]).fill);
        });
        svg.querySelectorAll('style').forEach(style => style.remove());
        svg.removeAttribute('data-svgplot');
        svg.setAttribute('font-family', 'Arial, sans-serif');
        svg.setAttribute('fill', '#111827');
        for (const line of svg.querySelectorAll('line'))
            line.setAttribute('stroke', line.classList.contains('grid-line') ? '#e5e7eb' : '#374151');
        const background = document.createElementNS(svg.namespaceURI, 'rect');
        const bounds = svg.getAttribute('viewBox').split(/[\s,]+/);
        ['x', 'y', 'width', 'height'].forEach((key, i) => background.setAttribute(key, bounds[i]));
        background.setAttribute('fill', '#fff');
        svg.prepend('\n\t', background);
    }
    return new XMLSerializer().serializeToString(svg);
}

async function checkNpmChart(browser, home) {
    const page = await browser.newPage();
    try {
        // npm keeps the README white even when the browser prefers dark mode.
        await page.setContent('<body style="background:white"><img width="730" src="' +
            new URL('/npm.svg', home) + '"></body>');
        const img = page.locator('img');
        await img.evaluate(el => el.decode());
        const render = async colorScheme => {
            await page.emulateMedia({ colorScheme });
            return img.screenshot();
        };
        assert.ok((await render('light')).equals(await render('dark')),
            'The npm README chart must stay light in both browser themes');
    } finally {
        await page.close();
    }
}

function median(times) {
    const samples = times.toSorted((a, b) => a - b);
    assert.equal(samples.length, 6);
    return ((samples[2] + samples[3]) / 2).toFixed(1);
}

async function checkSeries(panel, results, runtime, series) {
    const svg = panel.locator('div > svg');
    await svg.waitFor();
    const labels = Object.values(series);
    assert.equal(await svg.locator('.bar').count(), labels.length * results.length);
    assert.deepEqual(await svg.locator('.legend-label').allTextContents(), labels);
    assert.deepEqual(await panel.locator('tbody th').allTextContents(), labels);
    const medians = Object.keys(series).flatMap(key =>
        results.map(dataset => median(dataset[runtime][key])));
    assert.deepEqual(await panel.locator('tbody td').allTextContents(), medians);
    assert.ok(await svg.evaluate(chart => {
        const frame = chart.getBoundingClientRect();
        const plot = chart.querySelector('svg').getBoundingClientRect();
        const keys = [...chart.querySelectorAll('.legend-label')].map(key => key.getBoundingClientRect());
        return plot.width > frame.width * .9 && keys.every((key, i) =>
            key.right <= frame.right && key.bottom <= frame.bottom &&
            keys.slice(i + 1).every(next => next.top >= key.bottom || next.left >= key.right));
    }), 'Long labels should fit without shrinking the plot or overlapping');
    return svg;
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
        const panel = kind => page.locator('#' + runtime + '-' + kind);
        const memorySvg = await checkSeries(panel('memory'), memory.results, runtime, {
            off: 'Quail CSV · strings only',
            papaText: 'Papa Parse · strings only',
            native: 'Quail CSV type inference',
            papaparse: 'Quail CSV with Papa Parse rules',
            papaTyped: 'Papa Parse type inference',
        });
        const svg = await checkSeries(panel('typed'), report.results, runtime, {
            native1: 'Quail CSV type inference · 1 thread',
            native4: 'Quail CSV type inference · 4 workers',
            papaparse1: 'Quail CSV with Papa Parse rules · 1 thread',
            papaparse4: 'Quail CSV with Papa Parse rules · 4 workers',
            papaTyped: 'Papa Parse type inference · 1 thread',
        });
        await checkSeries(panel('strings'), report.results, runtime, {
            off1: 'Quail CSV · strings only · 1 thread',
            off4: 'Quail CSV · strings only · 4 workers',
            papaText: 'Papa Parse · strings only · 1 thread',
        });
        if (process.argv.includes('--write-charts')) {
            for (const [name, chart] of [['typing', svg], ['strings', memorySvg]]) {
                const target = new URL('../benchmarks/' + name + '-' + runtime + '.svg', import.meta.url);
                const markup = await chart.evaluate(serializeChart, target.href === npmChart.href);
                writeFileSync(target, markup.replace(/svgplot-\d+/g, 'svgplot-1')
                    .replace(/[ \t]+$/gm, '').replace(/\n{3,}/g, '\n\n') + '\n');
            }
        }
    }
    await checkNpmChart(page.context().browser(), home);
    assert.equal(await page.locator('.comparison select').count(), 0);
    await page.setViewportSize({ width: 375, height: 800 });
    await page.locator('#browser-strings .legend-label').first().waitFor({ state: 'detached' });
    assert.equal(await page.locator('.comparison .bar').count(), 104);
    assert.ok(await page.locator('.comparison').evaluateAll(panels =>
        panels.every(panel => panel.scrollWidth <= panel.clientWidth)),
        'Every label and all four timing columns should fit on a phone');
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
