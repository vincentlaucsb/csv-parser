import type { Module } from './simd.mjs';
import type { Value } from './index.js';

// Resolve Node builtins without introducing a browser import or a runtime dependency.
export const threads = typeof process === 'undefined' ? undefined : process.getBuiltinModule?.('node:worker_threads');
export const overlap = 4096;

export type Source = Blob | { size: number; handle: import('node:fs/promises').FileHandle };

export async function readSlice(file: Source, from: number, to: number) {
    // Keep one byte of CRLF lookahead beyond the speculative overlap.
    const end = Math.min(file.size, to + overlap + 1);
    if (file instanceof Blob) return file.slice(from, end).arrayBuffer();
    // Each read specifies its offset on the shared handle. A short
    // read is legal, so only zero bytes signals early EOF.
    checkSize(end - from);
    const buffer = new Uint8Array(end - from);
    for (let pos = 0; pos < buffer.length;) {
        const { bytesRead } = await file.handle.read(buffer, pos, buffer.length - pos, from + pos);
        if (!bytesRead) throw new Error('Unexpected EOF while reading CSV file');
        pos += bytesRead;
    }
    return buffer.buffer;
}

function checkSize(size: number) {
    if (size > 0x7fffffff) throw new RangeError('CSV input exceeds WASM32 capacity');
}

export function allocate(wasm: Module, size: number) {
    checkSize(size);
    const ptr = wasm._malloc(size || 1);
    if (!ptr) throw new RangeError('Insufficient WASM memory');
    return ptr;
}

const date = /^\d{4}-[01]\d-[0-3]\dT[0-2]\d:[0-5]\d(?::[0-5]\d(?:\.\d+)?)?(?:[+-][0-2]\d:[0-5]\d|Z)$/;
const numeric = /^\s*-?(?:\d+(?:\.\d*)?|\.\d+)(?:[eE][-+]?\d+)?\s*$/;
const enum Tag { Text, Number, True, False, Null, Timestamp, DateCandidate, UnicodeSpace, BigInt, Approximate }

export type Config = { delimiter: number; quote: number; dynamicTyping: number; header: boolean };
export type Batch = {
    bytes: Uint8Array<ArrayBuffer>;
    widths: Uint32Array<ArrayBuffer>;
    ends: Uint32Array<ArrayBuffer>;
    tags: Uint8Array<ArrayBuffer>;
    numbers: Float64Array<ArrayBuffer>;
};

export class Result {
    readonly rows: (Value[] | Record<string, Value>)[] = [];
    keys?: string[];
    append(text: string, widths: Uint32Array, ends: Uint32Array, tags: Uint8Array, numbers: Float64Array,
           header: boolean, dynamicTyping: number) {
        const rows = this.rows;
        let keys = this.keys;
        let start = 0, field = 0, number = 0;
        for (const width of widths) {
            if (keys && keys.length !== width) throw new SyntaxError('Wrong column count at row ' + (rows.length + 2));
            const row = new Array<Value>(width);
            for (let i = 0; i < width; ++i, ++field) {
                const end = ends[field];
                const tag = dynamicTyping ? tags[field] : Tag.Text;
                switch (tag) {
                    case Tag.Number: row[i] = numbers[number++]; break;
                    case Tag.Timestamp: row[i] = new Date(numbers[number++]); break;
                    case Tag.BigInt:
                    case Tag.Approximate: {
                        // Both builtins reject signed hexadecimal literals.
                        const raw = text.slice(start, end).trim();
                        const digits = raw.replace(/^[+-]/, '');
                        const negative = raw[0] === '-';
                        if (tag === Tag.BigInt) row[i] = negative ? -BigInt(digits) : BigInt(digits);
                        else row[i] = Number.isFinite(+digits) ? (negative ? -1 : 1) * +digits : text.slice(start, end);
                        break;
                    }
                    case Tag.True: row[i] = true; break;
                    case Tag.False: row[i] = false; break;
                    case Tag.Null: row[i] = null; break;
                    default: {
                        const s = text.slice(start, end);
                        if (tag === Tag.DateCandidate && date.test(s)) row[i] = new Date(s);
                        else if (tag === Tag.UnicodeSpace && numeric.test(s) && Math.abs(+s) < 2 ** 53) row[i] = +s;
                        else row[i] = s;
                    }
                }
                start = end;
            }
            if (!header) rows.push(row);
            else if (!keys) {
                keys = row as string[];
                if (new Set(keys).size !== width) throw new SyntaxError('Duplicate CSV header');
            } else {
                const record: Record<string, Value> = {};
                for (let i = 0; i < width; ++i) {
                    if (keys[i] === '__proto__') Object.defineProperty(record, keys[i], {
                        value: row[i], enumerable: true, writable: true, configurable: true,
                    });
                    else record[keys[i]] = row[i];
                }
                rows.push(record);
            }
        }
        this.keys = keys;
    }
}

export async function loadWasm() {
    // A tiny module containing i8x16.splat. Avoid masking network or initialization failures.
    const simd = WebAssembly.validate(new Uint8Array([
        0,97,115,109,1,0,0,0,1,5,1,96,0,1,123,3,2,1,0,10,8,1,6,0,65,0,253,15,11,
    ]));
    const factory = simd ? await import('./simd.mjs') : await import('./scalar.mjs');
    return factory.default();
}
