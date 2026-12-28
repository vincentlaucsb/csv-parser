import { execFileSync } from 'node:child_process';
import { copyFileSync, globSync, mkdirSync } from 'node:fs';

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
    if (process.argv[2] !== '--editor-only')
        for (const target of ['simd', 'scalar']) compile(target, 'dist');

    // Keep the editor and its virtual filesystem out of both parser binaries.
    // Inline this module's bytes so an embedded worker needs no asset URL.
    execFileSync('em++', [
        'src/editor_bridge.cpp', '../extras/csv_indexed.cpp', '../extras/csv_document.cpp',
        ...globSync(['../include/internal/*.cpp', '../include/internal/parser/*.cpp']).sort(),
        '-I../include', '-I../extras', '-I../third_party', '-std=c++17', '-O3', '-flto',
        '-DCLASSIFY_SCALAR_FLOAT_BACKEND_HEADER="fast_float/csv_fast_float_backend.hpp"',
        '-DCSV_ENABLE_THREADS=0', '-DCSV_NO_SIMD', '-DNDEBUG', '-fno-exceptions',
        '--no-entry', '-lembind', '-sALLOW_MEMORY_GROWTH', '-sMODULARIZE', '-sEXPORT_ES6',
        '-sENVIRONMENT=web,worker', '-sSINGLE_FILE', '-sEXPORTED_RUNTIME_METHODS=FS', '-sASYNCIFY',
        '-o', 'dist/editor_wasm.mjs',
    ], { stdio: 'inherit' });
}
