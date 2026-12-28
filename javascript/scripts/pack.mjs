import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { copyFileSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import { createHash } from 'node:crypto';

const npm = (cwd, ...args) => execFileSync(process.execPath, [process.env.npm_execpath, ...args],
    { cwd, encoding: 'utf8' });
const pkg = JSON.parse(readFileSync('package.json'));
const [pack] = JSON.parse(npm('.', 'pack', '--json', '--ignore-scripts'));
assert.equal(pack.name, pkg.name);
assert.equal(pack.version, pkg.version);
assert.deepEqual(pack.files.map(f => f.path).sort(), [
    'package.json', 'LICENSE', 'README.md', 'dist/index.js', 'dist/single.js', 'dist/index.d.ts', 'dist/LICENSE-fast_float',
    'dist/editor.js', 'dist/editor.d.ts', 'dist/editor_wasm.mjs',
    ...['engine', 'pool', 'worker'].flatMap(target => ['dist/' + target + '.js', 'dist/' + target + '.d.ts']),
    ...['simd', 'scalar'].flatMap(target => ['dist/' + target + '.mjs', 'dist/' + target + '.wasm']),
].sort());
const tarball = resolve(pack.filename);
const digest = createHash('sha256').update(readFileSync(tarball)).digest('hex');
console.log(pack.filename, pack.size, 'bytes packed,', pack.unpackedSize, 'unpacked, SHA-256', digest);
console.table(pack.files.map(({ path, size }) => ({ path, size })));

for (const target of ['node', 'browser']) {
    const cwd = mkdtempSync(join(tmpdir(), 'csv-' + target + '-'));
    try {
        writeFileSync(join(cwd, 'package.json'), JSON.stringify({ type: 'module', private: true }));
        npm(cwd, 'install', '--offline', '--ignore-scripts', '--no-fund', '--no-audit', tarball);
        const root = join(cwd, 'node_modules', pkg.name);
        const installed = JSON.parse(readFileSync(join(root, 'package.json')));
        assert.equal(installed.version, pkg.version);
        assert.deepEqual(installed.dependencies ?? {}, {});
        if (target === 'node') {
            copyFileSync('tests/types.ts', join(cwd, 'types.ts'));
            execFileSync(process.execPath, [resolve('node_modules/typescript/bin/tsc'), '--strict', '--noEmit',
                '--module', 'nodenext', '--target', 'es2022', 'types.ts'], { cwd, stdio: 'inherit' });
            writeFileSync(join(cwd, 'consumer.mjs'), [
                'import assert from "node:assert/strict";',
                'import { createCSV } from ' + JSON.stringify(pkg.name) + ';',
                'const csv = await createCSV();',
                'const rows = [{ id: 42, note: "é,😀" }];',
                'assert.deepEqual(csv.parse(csv.unparse(rows), { header: true, dynamicTyping: true }), rows);',
                'assert.equal(await csv.toBlob(rows).text(), csv.unparse(rows));',
            ].join('\n'));
            execFileSync(process.execPath, ['consumer.mjs'], { cwd, stdio: 'inherit' });
            copyFileSync('tests/node-workers.test.mjs', join(cwd, 'node-workers.test.mjs'));
            copyFileSync('tests/editor.test.mjs', join(cwd, 'editor.test.mjs'));
            execFileSync(process.execPath, ['--test', 'node-workers.test.mjs', 'editor.test.mjs'], { cwd, stdio: 'inherit' });
        } else {
            execFileSync(process.execPath, ['tests/browser.mjs', join(root, 'dist')], { stdio: 'inherit' });
        }
        console.log(target, 'consumer passed');
    } finally {
        rmSync(cwd, { recursive: true, force: true });
    }
}
