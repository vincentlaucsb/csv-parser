import assert from 'node:assert/strict';
import { mkdtempSync, readFileSync, rmSync, utimesSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

async function expectDownload(page, name, expected, action, confirm = true) {
    const isDirty = await page.isVisible('#unsaved');
    const response = page.waitForEvent('download');
    await action();
    const download = await response;
    assert.equal(download.suggestedFilename(), name);
    assert.ok(readFileSync(await download.path()).equals(Buffer.from(expected)),
        'Save must preserve untouched spans and replace just the edited records in ' + name);
    assert.equal(await page.isVisible('#unsaved'), isDirty);
    assert.equal(await page.isVisible('#confirm-saved'), isDirty);
    if (isDirty && confirm) {
        await page.click('#confirm-saved');
        assert.ok(await page.isHidden('#unsaved'));
    }
}

async function pauseNextRequest(page, type) {
    await page.evaluate(type => {
        const send = Worker.prototype.postMessage;
        Worker.prototype.postMessage = function (message, ...rest) {
            if (message.type !== type) return send.call(this, message, ...rest);
            Worker.prototype.postMessage = send;
            window.resumeRequest = () => {
                delete window.resumeRequest;
                send.call(this, message, ...rest);
            };
        };
    }, type);
}

export async function checkViewer(page, url) {
    const requests = [];
    page.context().on('request', request => requests.push(request.url()));
    const body = page.locator('#viewport tbody');
    const first = body.locator('tr').first();
    const cells = first.locator('button');
    const view = page.locator('#viewport');
    const edit = async (column, value, targets = cells) => {
        await targets.nth(column).dblclick();
        await page.fill('#cell-value', value);
        await page.click('#edit-value .primary');
        await page.locator('#save-file:enabled').waitFor();
        await page.locator('#edit-cell').waitFor({ state: 'hidden' });
        assert.equal(await targets.nth(column).textContent(), value);
    };
    const load = async (name, text) => {
        const picker = page.waitForEvent('filechooser');
        await page.click('#load-file');
        await (await picker).setFiles({ name, mimeType: 'text/csv', buffer: Buffer.from(text) });
        await page.locator('#save-file:enabled, #viewer-status.error').waitFor();
        assert.ok(await page.isEnabled('#save-file'), await page.textContent('#viewer-status'));
        await first.waitFor();
    };
    const checkDownload = (name, contents) =>
        expectDownload(page, name, contents, () => page.click('#save-file'));

    await page.setViewportSize({ width: 375, height: 800 });
    await page.goto(url);
    await first.waitFor();
    assert.ok(requests.some(path => path.endsWith('/editor-simd.wasm')));
    const version = name => new URL(requests.find(path => new URL(path).pathname.endsWith('/' + name)))
        .searchParams.get('v');
    assert.ok(version('viewer.js'));
    assert.equal(version('viewer-worker.js'), version('viewer.js'));
    assert.equal(await page.locator('.pager, #navigation').count(), 0);
    assert.ok(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth));
    await page.setViewportSize({ width: 1250, height: 850 });

    await page.setInputFiles('#local-file', {
        name: 'invalid.csv', mimeType: 'text/csv', buffer: Buffer.from('a,b\n3,\xff', 'latin1'),
    });
    await page.locator('#viewer-status.error').waitFor();
    assert.ok(await page.isDisabled('#save-file'));
    assert.equal(await body.count(), 0);

    // Leading notes, BOM, duplicate labels, quote escaping and a quoted CRLF.
    const preamble = '\uFEFF# morning survey\r\nid\tnote\tnote\r\n';
    const tsv = preamble + '1\t"first\r\nsecond"\t<em>café</em>\r\n2\tlast';
    await load('birds.tsv', tsv);
    await page.click('#file-settings summary');
    await page.selectOption('#heading', 'row');
    await page.fill('#header-number', '2');
    await page.click('#reload');
    await first.waitFor();
    assert.match(await page.textContent('#file-info'), /2 rows · 3 columns · Tab/);
    assert.deepEqual(await cells.allTextContents(), ['1', 'first\r\nsecond', '<em>café</em>']);
    assert.equal(await body.locator('em').count(), 0);
    await cells.nth(1).dblclick();
    await page.click('#edit-value .primary');
    await checkDownload('birds-edited.tsv', tsv);
    assert.ok(!requests.some(path => path.endsWith('/simd.wasm')), 'A clean save needs no writer');
    await edit(2, 'scratch');
    await edit(0, '003');
    await edit(2, '<em>café</em>');
    assert.equal(await first.locator('.changed').count(), 1);
    await edit(1, 'both\t"birds"\nhere');
    await checkDownload('birds-edited.tsv', preamble + '003\t"both\t""birds""\nhere"\t<em>café</em>\r\n2\tlast');
    assert.ok(requests.some(path => path.endsWith('/simd.wasm')));

    // Cross both the 10 MB input window and the native scroll range.
    // The last record has no newline.
    await page.click('#file-settings summary');
    await page.selectOption('#heading', 'auto');
    const prefix = 'id,place,note\r\n' + Array.from({ length: 500000 }, (_, i) =>
        i + ',Ojai,"sighting ' + i + '"\r\n').join('');
    assert.ok(prefix.length > 10000000);
    // Pause after the first block. The next part of the file could fail
    // to index, so the user should be able to browse but not edit yet.
    await pauseNextRequest(page, 'advance');
    await page.setInputFiles('#local-file', {
        name: 'many.csv', mimeType: 'text/csv', buffer: Buffer.from(prefix + '500000,Bend,end'),
    });
    await first.waitFor();
    await page.waitForFunction(() => !!window.resumeRequest);
    assert.ok(await page.isDisabled('#edit'));
    await cells.first().dblclick();
    await page.keyboard.press('ArrowRight');
    assert.equal(await page.textContent('#address'), 'B1');
    await page.keyboard.press('Enter');
    await page.keyboard.type('x');
    assert.ok(await page.isHidden('#edit-cell'));
    await page.keyboard.press('Delete');
    await page.evaluate(() => window.resumeRequest());
    await page.locator('#save-file:enabled').waitFor();
    assert.ok(await page.isEnabled('#edit'));
    assert.ok(await page.isHidden('#unsaved'));
    assert.equal(await cells.nth(1).textContent(), 'Ojai');
    await page.keyboard.press('ArrowLeft');
    assert.match(await page.textContent('#file-info'), /500,001 rows · 3 columns · Comma/);
    const rowCount = () => body.locator('tr').count();
    assert.ok(await rowCount() <= 64);
    await view.hover();
    await page.mouse.wheel(0, 114);
    await page.locator('#range').filter({ hasText: /^Rows 4–/ }).waitFor();
    await view.evaluate(grid => grid.scrollTop = (grid.scrollHeight - grid.clientHeight) / 2);
    const middle = body.getByText('sighting 250000', { exact: true });
    await middle.waitFor();
    assert.ok(await rowCount() <= 64);
    await page.keyboard.press('Control+g');
    assert.ok(await page.locator('#row-number').evaluate(el => document.activeElement === el));
    await page.fill('#row-number', '123456');
    await page.click('#jump button');
    await body.locator('.selected').filter({ hasText: /^123455$/ }).waitFor();
    await view.evaluate(grid => grid.scrollTop = grid.scrollHeight);
    const last = body.locator('tr').last().locator('button');
    await body.getByText('Bend').waitFor();
    assert.deepEqual(await last.allTextContents(), ['500000', 'Bend', 'end']);
    assert.ok(await view.evaluate(grid => {
        const box = grid.getBoundingClientRect();
        const head = grid.querySelector('thead').getBoundingClientRect();
        const bottom = grid.querySelector('tbody tr:last-child').getBoundingClientRect();
        return Math.abs(head.top - box.top) < 1 && Math.abs(bottom.bottom - box.top - grid.clientHeight) < 1;
    }), 'The column headers and the last row must both be visible');
    await edit(1, 'Bend, OR', last);
    await view.evaluate(grid => grid.scrollTop = 0);
    await first.getByText('sighting 0', { exact: true }).waitFor();
    assert.equal(await body.locator('.changed').count(), 0);
    assert.equal(await page.textContent('#address'), 'B500001');
    await view.evaluate(grid => grid.scrollTop = grid.scrollHeight);
    await body.locator('.changed.selected').filter({ hasText: 'Bend, OR' }).waitFor();
    assert.ok(await rowCount() <= 64);
    await checkDownload('many-edited.csv', prefix + '500000,"Bend, OR",end');

    // Scroll again while Undo is bringing an offscreen cell back.
    await view.evaluate(grid => grid.scrollTop = 0);
    await first.getByText('sighting 0', { exact: true }).waitFor();
    await pauseNextRequest(page, 'read');
    await page.click('#undo');
    await page.waitForFunction(() => !!window.resumeRequest);
    await view.evaluate(grid => grid.scrollTop = 0);
    await page.locator('#range').filter({ hasText: /^Rows 1–/ }).waitFor();
    await page.evaluate(() => window.resumeRequest());
    await first.getByText('sighting 0', { exact: true }).waitFor();
    assert.equal(await page.textContent('#value'), 'Bend');
    await page.click('#edit');
    assert.equal(await page.inputValue('#cell-value'), 'Bend');
    await page.click('#cancel-edit');
    await page.click('#redo');
    await body.locator('.changed.selected').filter({ hasText: 'Bend, OR' }).waitFor();
    assert.ok(await page.isHidden('#unsaved'));

    // An older cached worker can finish indexing but send no grid data
    // the new UI understands. Don't leave a blank, apparently ready file.
    await page.context().route('**/viewer-worker.js*', route => route.fulfill({
        contentType: 'text/javascript',
        body: `onmessage = () => postMessage({ type: 'progress', page: { rows: [['1']] },
            status: { complete: true, rows: 1, columns: 1, bytes: 1, delimiter: ',' } });`,
    }), { times: 1 });
    await page.reload();
    await page.locator('#viewer-status.error').waitFor();
    assert.match(await page.textContent('#viewer-status'), /reopen/);
    assert.ok(await page.isDisabled('#save-file'));
    await page.click('#sample');
    await first.waitFor();

    // Force fallback in the worker's own realm.
    await page.context().route('**/viewer-worker.js*', async route => {
        const response = await route.fetch();
        await route.fulfill({ response, body: 'WebAssembly.validate = () => false;\n' + await response.text() });
    });
    await page.reload();
    await first.waitFor();
    assert.ok(requests.some(path => path.endsWith('/editor.wasm')));
    await page.click('#file-settings summary');
    await page.selectOption('#heading', 'none');
    await page.selectOption('#separator', '|');
    await load('leading.csv', '\r\n'.repeat(50) + 'a|b\n1|2\n3|4');
    await page.keyboard.press('Control+End');
    await body.locator('.selected').filter({ hasText: /^4$/ }).waitFor();
    assert.equal(await page.textContent('#address'), 'B53');
    const wide = Array.from({ length: 256 }, (_, i) => 'field' + i).join('|');
    await load('wide.csv', wide);
    await view.evaluate(grid => grid.scrollLeft = grid.scrollWidth);
    await first.getByText('field255').waitFor();
    assert.ok(await cells.count() <= 20);
    assert.equal(await first.locator('th').evaluate(cell => cell.getBoundingClientRect().left), 0);
    await edit(-1, 'east|west');
    await page.keyboard.press('Control+Home');
    await first.getByText('field0', { exact: true }).waitFor();
    await page.keyboard.press('Control+End');
    await body.locator('.selected').filter({ hasText: 'east|west' }).waitFor();
    await checkDownload('wide-edited.csv', wide.replace('field255', '"east|west"'));

    // A missing trailing field and an empty field are different on disk.
    const uneven = '"sparrow"|07\nother|2|note';
    await load('short.csv', uneven);
    await edit(2, 'extra');
    await page.click('#undo');
    await page.locator('#save-file:enabled').waitFor();
    await checkDownload('short-edited.csv', uneven);
    await edit(1, '03');
    await checkDownload('short-edited.csv', 'sparrow|03\nother|2|note');
    await load('one.csv', 'bird');
    await edit(0, '');
    await expectDownload(page, 'one-edited.csv', '""', () => page.click('#save-file'), false);
    // A download event can't prove that the user kept the file.
    const discard = page.waitForEvent('dialog').then(async dialog => {
        assert.match(dialog.message(), /unsaved/i);
        await dialog.dismiss();
    });
    await Promise.all([page.click('#close-file'), discard]);
    await edit(0, '\uFEFF001');
    assert.ok(await page.isHidden('#confirm-saved'), 'An older copy cannot cover a later edit');
    await checkDownload('one-edited.csv', '"\uFEFF001"');

    const folder = mkdtempSync(join(tmpdir(), 'quail-source-'));
    try {
        const path = join(folder, 'changed.csv');
        writeFileSync(path, 'bird|001\nwren|002');
        await page.setInputFiles('#local-file', path);
        await page.locator('#save-file:enabled').waitFor();
        await edit(1, '007');
        writeFileSync(path, 'changed|outside|quail');
        utimesSync(path, 100, 100);
        await page.click('#save-file');
        await page.locator('#viewer-status.error').waitFor();
        assert.match(await page.textContent('#viewer-status'), /original file/);
        assert.ok(await page.isVisible('#unsaved'));
        assert.ok(await page.isHidden('#confirm-saved'));
        assert.equal(await cells.nth(1).textContent(), '007');
        page.once('dialog', dialog => dialog.accept());
    } finally {
        rmSync(folder, { recursive: true, force: true });
    }
    await page.click('#close-file');
    assert.ok(await page.isDisabled('#save-file'));
    assert.equal(await body.count(), 0);
    assert.ok(requests.every(path => path.startsWith(url) || path.startsWith('blob:')),
        'Local inputs should never leave the viewer');
}

export async function checkOffline(page, url) {
    const context = page.context();
    await page.goto(url);
    await page.locator('#offline.ready').waitFor({ timeout: 10000 });
    const tools = await context.newCDPSession(page);
    const { installabilityErrors } = await tools.send('Page.getInstallabilityErrors');
    assert.deepEqual(installabilityErrors, []);
    const manifest = await page.evaluate(async () => {
        const link = document.querySelector('link[rel=manifest]');
        const app = await (await fetch(link.href)).json();
        const registration = await navigator.serviceWorker.ready;
        const sizes = await Promise.all(app.icons.map(async icon => {
            const image = new Image();
            image.src = icon.src;
            await image.decode();
            return image.naturalWidth + 'x' + image.naturalHeight;
        }));
        return {
            start: new URL(app.start_url, link.href).href, scope: registration.scope,
            mode: app.display, sizes, declared: app.icons.map(icon => icon.sizes),
        };
    });
    assert.equal(manifest.start, url);
    assert.equal(manifest.scope, url);
    assert.equal(manifest.mode, 'standalone');
    assert.deepEqual(manifest.sizes, manifest.declared);
    assert.ok(manifest.sizes.includes('192x192') && manifest.sizes.includes('512x512'));

    // Clear the ordinary HTTP cache. Even the first edited download must
    // work with only the service worker and a local file.
    await tools.send('Network.clearBrowserCache');
    await context.setOffline(true);
    await page.reload();
    const cells = page.locator('#viewport tbody button');
    await cells.first().waitFor();
    assert.equal(await page.evaluate(() => navigator.serviceWorker.controller?.scriptURL), url + 'sw.js');
    assert.ok(await page.evaluate(async () => {
        try {
            await fetch('../javascript/index.html', { cache: 'no-store' });
            return false;
        } catch {
            return true;
        }
    }), 'The docs outside the scope must be unreachable offline');
    const cacheContents = () => page.evaluate(async () => {
        const name = (await caches.keys()).find(key => key.startsWith('quail-csv:'));
        const cache = await caches.open(name);
        return (await cache.keys()).map(entry => entry.url).sort();
    });
    const before = await cacheContents();
    for (const asset of ['editor-simd.wasm', 'editor.wasm', 'scalar.wasm', 'simd.wasm', 'index.js',
        'viewer.js', 'viewer-worker.js', 'LICENSE-tanstack-virtual']) {
        assert.ok(before.includes(url + asset), 'Missing offline asset ' + asset);
    }
    const download = (name, contents) =>
        expectDownload(page, name, contents, () => page.keyboard.press('Control+s'));
    const ready = () => page.locator('#save-file:enabled').waitFor();
    const address = cell => page.locator('#address').filter({ hasText: new RegExp('^' + cell + '$') }).waitFor();
    await page.setInputFiles('#local-file', {
        name: 'local.csv', mimeType: 'text/csv', buffer: Buffer.from('name,id\r\nQuail,001\r\nWren,002'),
    });
    await ready();
    await cells.first().click();
    await page.keyboard.press('ArrowRight');
    await address('B1');
    await page.keyboard.press('Enter');
    await page.fill('#cell-value', 'Discard this');
    await page.keyboard.press('Escape');
    assert.equal(await cells.nth(1).textContent(), '001');
    await page.keyboard.type('007');
    await page.keyboard.press('Enter');
    await address('B2');
    await page.keyboard.press('Control+z');
    await ready();
    assert.equal(await cells.nth(1).textContent(), '001');
    assert.ok(await page.isHidden('#unsaved'));
    await page.keyboard.press('Control+Shift+z');
    await ready();
    assert.equal(await cells.nth(1).textContent(), '007');
    await download('local-edited.csv', 'name,id\r\nQuail,007\r\nWren,002');
    await page.click('#new');
    await page.fill('#new-name', 'field-notes');
    await page.fill('#new-rows', '41');
    await page.fill('#new-columns', '17');
    await page.click('#create .primary');
    await ready();
    assert.match(await page.textContent('#file-info'), /41 rows · 17 columns/);
    await page.keyboard.press('Control+End');
    await address('Q41');
    await page.keyboard.press('ArrowUp');
    await page.keyboard.press('ArrowLeft');
    await address('P40');
    await page.keyboard.press('ArrowDown');
    await address('P41');
    await page.keyboard.press('ArrowRight');
    await address('Q41');
    await page.click('#edit');
    await page.fill('#cell-value', 'new, local');
    await page.click('#edit-value .primary');
    await ready();
    await page.keyboard.press('Control+Home');
    await address('A1');
    await page.click('#undo');
    await address('Q41');
    assert.equal(await page.textContent('#value'), '');
    await page.click('#redo');
    await ready();
    assert.equal(await page.textContent('#value'), 'new, local');
    const row = ','.repeat(16);
    await download('field-notes.csv', (row + '\r\n').repeat(40) + row + '"new, local"\r\n');
    await page.goto(url + 'index.html');
    await cells.first().waitFor();
    assert.equal(await page.textContent('#filename'), 'quail-sightings.csv');
    assert.deepEqual(await cacheContents(), before);
    await context.setOffline(false);
}
