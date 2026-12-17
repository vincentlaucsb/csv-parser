import { build } from 'esbuild';
import { readFileSync, writeFileSync } from 'node:fs';
import { basename, dirname } from 'node:path';

// Keep one copy of each binary in the module. A worker gets the same
// constants in its script, so neither environment needs an asset URL.
const binaries = Object.fromEntries(['simd', 'scalar'].map(name =>
    [name, readFileSync('dist/' + name + '.wasm', 'base64')]));
const prelude = 'const quailBytes=' + JSON.stringify(binaries) + ';\n';

async function bundle(entry, worker) {
    const result = await build({
        entryPoints: ['dist/' + entry + '.js'], bundle: true, write: false,
        format: 'esm', target: 'es2022', minify: true,
        // Emscripten gets the bytes directly. It needs neither Node's
        // filesystem adapter nor the URL of the original glue module.
        define: { 'globalThis.process': 'undefined', 'import.meta.url': '""' },
        plugins: [{
            name: 'inline-quail',
            setup(builder) {
                // Resolve the unreachable dynamic import even in bundlers
                // that inspect both branches of environment detection.
                builder.onResolve({ filter: /^node:module$/ }, () => ({ path: 'unused', namespace: 'inline' }));
                builder.onLoad({ filter: /.*/, namespace: 'inline' }, () => ({ contents: 'export {}' }));
                builder.onLoad({ filter: /[\\/](simd|scalar)\.mjs$/ }, ({ path, suffix }) => {
                    if (suffix) return;
                    const name = basename(path, '.mjs');
                    return { resolveDir: dirname(path), contents: `
                        import init from './${name}.mjs?glue';
                        export default () => init({
                            locateFile: name => name,
                            wasmBinary: Uint8Array.from(atob(quailBytes.${name}), c => c.charCodeAt(0))
                        });
                    ` };
                });
                builder.onLoad({ filter: /[\\/]pool\.js$/ }, ({ path }) => ({
                    contents: 'function __quailWorkerSource(){return "const quailBytes="+JSON.stringify(quailBytes)+";"+'
                        + JSON.stringify(worker) + '}\n' + readFileSync(path, 'utf8'),
                    resolveDir: dirname(path),
                }));
            },
        }],
    });
    return result.outputFiles[0].text;
}

const worker = await bundle('worker');
const main = await bundle('index', worker);
const notices = ['LICENSE', 'dist/LICENSE-fast_float'].map(path => readFileSync(path, 'utf8')).join('\n');
writeFileSync('dist/single.js', '/*!\n' + notices + '\n*/\n' + prelude + main);
