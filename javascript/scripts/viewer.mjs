import { execFileSync } from 'node:child_process';
import { globSync, mkdirSync } from 'node:fs';

// Only the docs viewer needs a virtual file system and the indexed editor.
// Keep both out of the npm package and the regular playground.
mkdirSync('build/viewer', { recursive: true });
const flags = [
    'src/viewer.cpp', '../extras/document/csv_indexed.cpp', '../extras/document/paging.cpp',
    ...globSync(['../include/internal/*.cpp', '../include/internal/parser/*.cpp', '../include/internal/source/*.cpp']).sort(),
    '-I../include', '-I../extras', '-I../third_party', '-std=c++17', '-O3', '-flto',
    '-DCLASSIFY_SCALAR_FLOAT_BACKEND_HEADER="fast_float/csv_fast_float_backend.hpp"',
    '-DNDEBUG', '-fno-exceptions', '--no-entry',
    '-lembind', '-lworkerfs.js', '-sALLOW_MEMORY_GROWTH', '-sMODULARIZE', '-sEXPORT_ES6',
    '-sENVIRONMENT=worker', '-sEXPORTED_RUNTIME_METHODS=FS,WORKERFS,HEAPU8',
];

for (const [name, options] of [['editor', ['-DCSV_NO_SIMD']], ['editor-simd', ['-msimd128', '-msse2']]]) {
    execFileSync('em++', [...flags, ...options, '-o', 'build/viewer/' + name + '.mjs'], { stdio: 'inherit' });
}
