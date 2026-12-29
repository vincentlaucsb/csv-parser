import { execFileSync } from 'node:child_process';
import { copyFileSync, mkdirSync } from 'node:fs';

function compile(target, dir, flags = []) {
    execFileSync('em++', [
        'src/bridge.cpp', '-I../include', '-I../third_party', '-std=c++17', '-O3', '-flto',
        '-fno-exceptions', '-DNDEBUG', '--no-entry', '-sALLOW_MEMORY_GROWTH',
        '-sMODULARIZE', '-sEXPORT_ES6', '-sENVIRONMENT=web,worker,node', '-sFILESYSTEM=0',
        '-sINITIAL_HEAP=4194304',
        '-sEXPORTED_RUNTIME_METHODS=HEAPU8', '-sEXPORTED_FUNCTIONS=_malloc,_free',
        ...target === 'simd' ? ['-msimd128', '-msse2'] : ['-DCSV_NO_SIMD'],
        ...flags, '-o', dir + '/' + target + '.mjs',
    ], { stdio: 'inherit' });
}

if (process.argv[2] === '--decode-benchmark') {
    for (const rows of [256, 16384]) {
        const dir = 'build/rows-' + rows;
        mkdirSync(dir, { recursive: true });
        for (const file of ['index.js', 'engine.js', 'pool.js']) copyFileSync('dist/' + file, dir + '/' + file);
        compile('simd', dir, ['-DCSV_JS_BATCH_ROWS=' + rows]);
    }
} else {
    mkdirSync('dist', { recursive: true });
    copyFileSync('../LICENSE', 'LICENSE');
    copyFileSync('../third_party/fast_float/LICENSE-MIT', 'dist/LICENSE-fast_float');
    for (const target of ['simd', 'scalar']) compile(target, 'dist');
}
