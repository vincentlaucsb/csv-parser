import assert from 'node:assert/strict';
import { pathToFileURL } from 'node:url';
import { chromium } from 'playwright';

const browser = await chromium.launch({ channel: process.env.TRACE_BROWSER });
try {
    const page = await browser.newPage();
    page.setDefaultTimeout(4000);
    const failures = [];
    page.on('pageerror', error => failures.push(error.message));
    page.on('dialog', dialog => {
        failures.push(dialog.message());
        dialog.dismiss();
    });
    page.on('request', request => {
        if (!request.url().startsWith('file:')) failures.push(request.url());
    });
    const open = async path => page.goto(pathToFileURL(path).href);
    const text = selector => page.locator(selector).textContent();
    const click = selector => page.locator(selector).first().click();
    for (const path of ['docs/html/csv_tuning.html', 'docs/html/index.html']) {
        await open(path);
        await click('a[href="trace.html"]');
        assert.match(page.url(), /\/trace.html$/);
    }
    assert.match(await text('#desc'), /Byte 29/);
    assert.equal(await text('.bytes .focus'), ',');
    await click('#hex');
    assert.equal(await text('.bytes .focus'), '2c');
    await click('#off');
    assert.match(await text('#step'), /ROW 2/);
    assert.equal(await page.locator('.track .on').count(), 0);
    await click('#on');
    await page.getByRole('button', { name: 'Reuse', exact: true }).click();
    assert.match(await text('#step'), /ROW 3.*REUSE/);
    assert.match(await text('#code .hit'), /separators = cursor->separators/);
    await page.keyboard.press('ArrowLeft');
    assert.match(await text('#step'), /RESUME/);
    await click('#next');
    assert.match(await text('#block'), /BLOCK 21/i);
    // Publish must never jump from the terminator back to the row's first byte.
    const demo = JSON.parse(await text('#capture')).samples[0];
    const seek = async (row, kind, run = 0) => {
        const index = demo.runs[run].events.findIndex(e => e.row === row && e.kind === kind);
        assert.ok(index >= 0);
        await page.locator('#seek').evaluate((slider, i) => {
            slider.value = i;
            slider.dispatchEvent(new Event('input'));
        }, index);
    };
    const focus = () => page.locator('.bytes .focus').getAttribute('title');
    const published = () => page.locator('.bytes .published').allTextContents();
    await page.setViewportSize({ width: 1440, height: 900 });
    await click('#text');
    await seek(3, 'stage');
    assert.match(await focus(), /^Byte 44 /);
    await click('#next');
    const boundary = await focus();
    assert.equal(await page.locator('#items tr').count(), 2);
    await click('#next');
    assert.match(await text('#step'), /ROW 3.*PUBLISH.*BYTE 44/);
    assert.equal(await focus(), boundary);
    assert.deepEqual(await published(), ['3', 'P', 'e', 'a', 'r']);
    assert.equal(await page.locator('.bytes .bracket').count(), 2);
    assert.ok(await page.isVisible('#history'));
    assert.deepEqual(await page.locator('#items .latest td').allTextContents(), ['[2]', '3', '"Pear"']);
    await click('#prev');
    assert.equal(await page.locator('#items tr').count(), 2);
    assert.equal(await page.locator('.bracket').count(), 0);
    await page.setViewportSize({ width: 390, height: 844 });
    await seek(1, 'header');
    await seek(3, 'pause');
    const scroll = await page.locator('#grid').evaluate(grid => grid.scrollLeft);
    await click('#next');
    assert.equal(await page.locator('#grid').evaluate(grid => grid.scrollLeft), scroll);
    const label = await page.locator('.bytes span').boundingBox();
    assert.ok((await page.locator('.bracket').first().boundingBox()).x >= label.x + label.width);
    await page.setViewportSize({ width: 1440, height: 900 });
    await seek(4, 'publish');
    assert.deepEqual(await published(), ['4', 'A', '"', '"', 'B']);
    await click('#off');
    assert.match(await text('#step'), /PUBLISH.*BYTE 55/);
    assert.deepEqual(await published(), ['4', 'A', '"', '"', 'B']);
    await click('#on');
    await seek(18, 'publish');
    assert.match(await text('#step'), /PUBLISH.*EOF/);
    assert.equal(await page.locator('#items tr').count(), 18);
    await seek(1, 'header');
    assert.equal(await page.locator('#items tr').count(), 0);
    await click('#summaryTab');
    await click('#strip button');
    assert.match(await text('#position'), /DFA \[84, 94\)/);
    await click('#next');
    assert.match(await text('#step'), /FALLBACK/);
    assert.match(await text('#source'), /parser\/core\.hpp:\d+$/);
    assert.match(await text('#code .hit'), /while \(this->data_pos_ < in\.size\(\)\)/);
    await click('#later');
    assert.match(await text('#position'), /DFA \[94, 105\)/);
    await click('#later');
    assert.match(await text('#position'), /DFA \[105, 117\)/);
    await click('#earlier');
    assert.match(await text('#step'), /ROW 9/);
    await click('#return');
    await page.selectOption('#order', { index: 1 });
    assert.match(await text('#list button:first-child'), /Byte 105/);
    await page.selectOption('#file', { index: 1 });
    assert.match(await text('#step'), /DENSE/);
    await click('#next');
    assert.equal(await page.locator('.bracket').count(), 1);
    assert.equal(await page.locator('#items tr').count(), 1);
    await open('build/capped.html');
    assert.ok(await page.isVisible('#summary'));
    const native = JSON.parse(await text('#capture')).samples[0].runs[0];
    assert.ok(native.truncated);
    await page.setViewportSize({ width: 390, height: 844 });
    assert.ok(await page.isHidden('#history'));
    for (const [i, item] of native.index.entries()) {
        await page.locator('#list button').nth(i).click();
        assert.ok((await text('#position')).includes(item.detail));
        assert.ok((await text('#source')).endsWith(item.site.split('/').pop()));
        assert.ok((await text('#step')).endsWith('BYTE ' + item.a));
        await click('#next');
        assert.ok((await text('#source')).endsWith(item.handoff.split('/').pop()));
        assert.equal(await page.evaluate(() => document.documentElement.scrollWidth), 390);
        await click('#return');
    }
    await open('build/hostile.html');
    await click('#replayTab');
    await page.getByRole('button', { name: 'Publish', exact: true }).click();
    assert.match(await text('#source'), /csv_binding\.hpp:\d+$/);
    assert.match(await text('#code .hit'), /commit_bound_value/);
    assert.doesNotMatch(await text('#code'), /CSV_TRACE_CAPTURE/);
    assert.ok(await page.locator('#code').evaluate(el => el.scrollWidth <= el.clientWidth));
    assert.ok((await text('#members')).includes('é</script>'));
    assert.deepEqual(failures, []);
    console.log('Offline replay and fallback navigation passed.');
} finally {
    await browser.close();
}
