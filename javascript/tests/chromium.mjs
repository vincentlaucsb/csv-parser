import { chromium } from 'playwright';
import { createServer } from 'node:http';
import { createReadStream } from 'node:fs';
import { once } from 'node:events';
import { join } from 'node:path';

export const assets = ['index.js', 'engine.js', 'pool.js', 'worker.js', 'scalar.mjs', 'simd.mjs', 'scalar.wasm', 'simd.wasm'];

export function inChromium(run, dist, files) {
    return inBrowser(chromium, run, dist, files);
}

// Serve a fixed allowlist so the browser must load the actual ESM and WASM resources.
export async function inBrowser(engine, run, dist = 'dist', files = {}) {
    const routes = new Map(Object.entries(files));
    for (const name of assets)
        routes.set('/' + name, join(dist, name));
    const server = createServer((request, response) => {
        const url = request.url.split('?')[0];
        if (url === '/') return response.writeHead(200, { 'Content-Type': 'text/html' })
            .end('<!doctype html><meta charset="utf-8">');
        if (!routes.has(url)) return response.writeHead(404).end();
        response.setHeader('Content-Type', url.endsWith('.html') || url.endsWith('/') ? 'text/html;charset=utf-8'
            : url.endsWith('.webmanifest') ? 'application/manifest+json'
            : url.endsWith('.css') ? 'text/css'
            : url.endsWith('.svg') ? 'image/svg+xml'
            : url.endsWith('.webp') ? 'image/webp'
            : url.endsWith('.png') ? 'image/png'
            : url.endsWith('.wasm') ? 'application/wasm'
            : url.endsWith('.json') ? 'application/json'
            : url.endsWith('.csv') ? 'text/csv' : 'text/javascript');
        createReadStream(routes.get(url)).on('error', () => response.destroy()).pipe(response);
    });
    server.listen(0, '127.0.0.1');
    await once(server, 'listening');
    let browser;
    try {
        browser = await engine.launch();
        const page = await browser.newPage();
        await page.goto('http://127.0.0.1:' + server.address().port);
        await run(page, browser.version());
    } finally {
        await browser?.close();
        server.close();
    }
}
