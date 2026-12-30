// Assemble the entire app in its own Pages directory. No npm runtime or
// documentation assets outside this directory are needed to work offline.
import { createHash } from 'node:crypto';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { chromium } from 'playwright';
import { buildSync } from 'esbuild';

const root = fileURLToPath(new URL('../', import.meta.url));
const output = process.argv[2] ?? join(root, '../docs/html/web-viewer');
const assets = new Map();
function include(folder, ...names) {
    for (const name of names) assets.set(name, readFileSync(join(root, folder, name)));
}

include('web-viewer', 'manifest.webmanifest', 'viewer.css', 'install.js');
assets.set('LICENSE-tanstack-virtual', readFileSync(join(root, 'node_modules/@tanstack/virtual-core/LICENSE')));

// Bundle the UI and the worker separately. Keep the large WebAssembly
// imports lazy and stamp both entry points with the same build revision.
const revision = createHash('sha256');
for (const name of ['viewer.js', 'viewer-worker.js']) {
    const { outputFiles } = buildSync({
        entryPoints: [join(root, 'web-viewer', name)],
        bundle: true,
        format: 'esm',
        minify: true,
        write: false,
        external: ['./editor.mjs', './editor-simd.mjs', './index.js'],
    });
    assets.set(name, outputFiles[0].contents);
    revision.update(outputFiles[0].contents);
}
const html = readFileSync(join(root, 'web-viewer/index.html'), 'utf8');
assets.set('index.html', html.replace('src="viewer.js"', 'src="viewer.js?v=' + revision.digest('hex').slice(0, 16) + '"'));
include('build/viewer', 'editor.mjs', 'editor.wasm', 'editor-simd.mjs', 'editor-simd.wasm');
include('dist', 'index.js', 'engine.js', 'pool.js', 'worker.js', 'scalar.mjs',
    'scalar.wasm', 'simd.mjs', 'simd.wasm', 'LICENSE-fast_float');
include('.', 'LICENSE');

// Use the same artwork as the docs. The Pages build already has Chromium.
const bird = readFileSync(join(root, 'docs/_static/quail.webp')).toString('base64');
const browser = await chromium.launch();
try {
    const page = await browser.newPage();
    for (const { src, sizes, purpose } of JSON.parse(assets.get('manifest.webmanifest')).icons) {
        const size = parseInt(sizes, 10);
        const png = await page.evaluate(async ({ bird, size, purpose }) => {
            const logo = new Image();
            logo.src = 'data:image/webp;base64,' + bird;
            await logo.decode();
            const canvas = document.createElement('canvas');
            canvas.width = canvas.height = size;
            const pen = canvas.getContext('2d');
            pen.fillStyle = '#ffe4a2';
            pen.fillRect(0, 0, size, size);
            const margin = size * (purpose === 'maskable' ? 0.17 : 0.07);
            pen.drawImage(logo, margin, margin, size - 2 * margin, size - 2 * margin);
            return canvas.toDataURL().split(',')[1];
        }, { bird, size, purpose });
        assets.set(src, Buffer.from(png, 'base64'));
    }
} finally {
    await browser.close();
}

const worker = readFileSync(join(root, 'web-viewer/sw.js'), 'utf8');
const hash = createHash('sha256').update(worker);
mkdirSync(output, { recursive: true });
for (const [name, content] of assets) {
    hash.update(name).update(content);
    writeFileSync(join(output, name), content);
}
writeFileSync(join(output, 'sw.js'), worker
    .replace('/* assets */', JSON.stringify([...assets.keys()]))
    .replace('__VERSION__', hash.digest('hex').slice(0, 20)));
