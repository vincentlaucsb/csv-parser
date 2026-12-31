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
    await click('#summaryTab');
    await click('#strip button');
    assert.match(await text('#position'), /DFA \[84, 94\)/);
    await click('#next');
    assert.match(await text('#step'), /FALLBACK/);
    assert.match(await text('#code .hit'), /parse_prepared_prefix/);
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
    await open('build/capped.html');
    assert.ok(await page.isVisible('#summary'));
    const native = JSON.parse(await text('#capture')).samples[0].runs[0];
    assert.ok(native.truncated);
    await page.setViewportSize({ width: 390, height: 844 });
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
