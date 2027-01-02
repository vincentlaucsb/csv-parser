import { allocate, loadWasm, readSlice, Result, threads, type Config, type Source } from './engine.js';
import { Pool } from './pool.js';
import type { Module } from './simd.mjs';

export type Input = string | Uint8Array | ArrayBuffer;
export type Value = string | number | bigint | boolean | Date | null;
export type Rows = readonly (readonly (Value | undefined)[])[] | readonly Record<string, Value | undefined>[];
export interface WriteOptions {
    delimiter?: string;
    quoteChar?: string;
    /** Include column names for object rows (default true). */
    header?: boolean;
}
export interface NumberOptions {
    /** Representation outside the JS safe integer range. Defaults to string. */
    largeIntegers?: 'string' | 'bigint' | 'number';
    preserveLeadingZeros?: boolean;
    hex?: boolean;
}
export interface DynamicTypingOptions {
    number?: boolean | NumberOptions;
    boolean?: boolean;
    date?: boolean;
    empty?: 'null' | 'string';
}
export type DynamicTyping = boolean | 'papaparse' | DynamicTypingOptions;
export interface ParseOptions extends WriteOptions {
    /** Use the first row as object keys (default false). */
    header?: boolean;
    /** False preserves text. True and {} use native defaults. */
    dynamicTyping?: DynamicTyping;
}
export interface WritableFile {
    createWritable(): Promise<{
        write(data: Uint8Array<ArrayBuffer>): Promise<void>;
        close(): Promise<void>;
        abort(): Promise<void>;
    }>;
}

type Enabled<O, K> = K extends keyof O ? true extends O[K] ? true : false : false;
type Cell<O extends ParseOptions> = 'dynamicTyping' extends keyof O
    ? [O['dynamicTyping']] extends [false | undefined] ? string : Value : string;
type Parsed<O extends ParseOptions> = O extends { header: true } ? Record<string, Cell<O>>[]
    : Enabled<O, 'header'> extends true ? Record<string, Cell<O>>[] | Cell<O>[][] : Cell<O>[][];

export interface FileOptions extends ParseOptions {
    /** Parser worker count for asynchronous reads. Use 1 to force serial execution. */
    workers?: number;
}

export interface CSV {
    /** Read a local path or file URL in Node.js. */
    parseFile(path: string | URL, options?: undefined): Promise<string[][]>;
    parseFile<const O extends FileOptions>(path: string | URL, options: O): Promise<Parsed<O>>;
    parse(input: Blob, options?: undefined): Promise<string[][]>;
    parse<const O extends FileOptions>(input: Blob, options: O): Promise<Parsed<O>>;
    parse(input: Input, options?: undefined): string[][];
    parse<const O extends ParseOptions>(input: Input, options: O & { workers?: never }): Parsed<O>;
    /** Terminate the worker pool. A later file parse can create a new pool. */
    dispose(): void;
    unparse(rows: Rows, options?: WriteOptions): string;
    toBlob(rows: Rows, options?: WriteOptions): Blob;
    writeTo(file: WritableFile, rows: Rows, options?: WriteOptions): Promise<void>;
}

// Both runtimes pay for worker startup. Node path reads scale sooner than browser slices.
function automaticWorkers(bytes: number) {
    const cores = threads ? process.getBuiltinModule('node:os').availableParallelism()
        : globalThis.navigator?.hardwareConcurrency ?? 1;
    if (bytes < 16_000_000 || cores < 4) return 1;
    return cores >= 8 && (threads || bytes >= 64_000_000) ? 8 : 4;
}

const encoder = new TextEncoder();
const decoder = new TextDecoder('utf-8', { fatal: true, ignoreBOM: true });

function validateOptions(value: ParseOptions) {
    if (!value || typeof value !== 'object' || Array.isArray(value)) throw new TypeError('Expected CSV options');
}

// Shared with Typing in bridge.cpp. Resolve once, before any async reads.
const enum Typing {
    Papa = 1, Numbers = 2, Hex = 4, PreserveZeros = 8, BigInt = 16,
    Approximate = 32, Booleans = 64, Dates = 128, Null = 256,
}

function checkKeys(value: object, keys: string[]) {
    validateOptions(value);
    if (![Object.prototype, null].includes(Object.getPrototypeOf(value)))
        throw new TypeError('Expected a plain typing options object');
    for (const key of Object.keys(value))
        if (!keys.includes(key)) throw new TypeError('Unknown typing option ' + key);
}

function typingMask(value: DynamicTyping): number {
    if (value === false) return 0;
    if (value === 'papaparse') return Typing.Papa;
    if (value === true) value = {};
    checkKeys(value, ['number', 'boolean', 'date', 'empty']);
    const { number: numbers = true, boolean: booleans = true, date: dates = true, empty = 'null' } = value;
    if (typeof booleans !== 'boolean' || typeof dates !== 'boolean' || !['null', 'string'].includes(empty))
        throw new TypeError('Invalid boolean, date or empty setting');
    const flags = (booleans ? Typing.Booleans : 0) | (dates ? Typing.Dates : 0) |
        (empty === 'null' ? Typing.Null : 0);
    if (numbers === false) return flags;
    if (numbers === true) return flags | Typing.Numbers | Typing.Hex;
    checkKeys(numbers, ['hex', 'preserveLeadingZeros', 'largeIntegers']);
    const { hex = true, preserveLeadingZeros = false, largeIntegers = 'string' } = numbers;
    if (typeof hex !== 'boolean' || typeof preserveLeadingZeros !== 'boolean' ||
        !['string', 'bigint', 'number'].includes(largeIntegers)) throw new TypeError('Invalid number setting');
    return flags | Typing.Numbers | (hex ? Typing.Hex : 0) | (preserveLeadingZeros ? Typing.PreserveZeros : 0) |
        (largeIntegers === 'bigint' ? Typing.BigInt : largeIntegers === 'number' ? Typing.Approximate : 0);
}

function options(value: ParseOptions, reading: boolean): Config {
    validateOptions(value);
    for (const key of Object.keys(value)) {
        if (!['delimiter', 'quoteChar', 'header'].includes(key) && !(reading && key === 'dynamicTyping'))
            throw new TypeError('Unsupported CSV option ' + key);
    }
    const { delimiter = ',', quoteChar = '"', header = !reading, dynamicTyping = false } = value;
    for (const char of [delimiter, quoteChar]) {
        if (typeof char !== 'string' || char.length !== 1 || !/^[\x01-\x7f]$/.test(char) || /[\r\n]/.test(char))
            throw new TypeError('delimiter and quoteChar must each be one non-NUL, non-newline ASCII character');
    }
    if (delimiter === quoteChar) throw new TypeError('delimiter and quoteChar must be different');
    if (typeof header !== 'boolean') throw new TypeError('header must be a boolean');
    return { delimiter: delimiter.charCodeAt(0), quote: quoteChar.charCodeAt(0), header,
        dynamicTyping: typingMask(dynamicTyping) };
}

function parse(wasm: Module, input: Input, config: Config) {
    const { delimiter, quote, header, dynamicTyping } = config;
    if (input instanceof ArrayBuffer) input = new Uint8Array(input);
    if (typeof input !== 'string' && !(input instanceof Uint8Array))
        throw new TypeError('Expected a string, Uint8Array or ArrayBuffer');
    const capacity = typeof input === 'string' ? input.length * 3 : input.length;
    const base = allocate(wasm, capacity);
    const result = new Result();
    try {
        let cursor = base;
        const target = wasm.HEAPU8.subarray(base, base + capacity);
        let size = input.length;
        if (typeof input === 'string') size = encoder.encodeInto(input, target).written;
        else target.set(input);
        if (size >= 3 && target[0] === 239 && target[1] === 187 && target[2] === 191) {
            cursor += 3;
            size -= 3;
        }
        while (size) {
            const ptr = wasm._scan(cursor, size, delimiter, quote, dynamicTyping, header && !result.keys);
            if (!ptr) throw new SyntaxError('Malformed or unterminated CSV quote in batch starting at byte ' + (cursor - base));
            // Every call can grow memory, invalidating all previous views.
            const memory = wasm.HEAPU8.buffer;
            const [used, count, fields, length, widthsPtr, endsPtr, tagsPtr, numbersPtr] = new Uint32Array(memory, ptr, 8);
            const widths = new Uint32Array(memory, widthsPtr, count);
            const ends = new Uint32Array(memory, endsPtr, fields);
            const tags = new Uint8Array(memory, tagsPtr, dynamicTyping ? fields : 0);
            const numbers = new Float64Array(memory, numbersPtr);
            const bytes = new Uint8Array(memory, cursor, length);
            const text = decoder.decode(bytes);
            if (text.length !== length && !wasm._convert_offsets(cursor, length, endsPtr, fields, false))
                throw new TypeError('Invalid UTF-8 field boundary');
            result.append(text, widths, ends, tags, numbers, header, dynamicTyping);
            cursor += used;
            size -= used;
        }
        return result.rows;
    } finally {
        wasm._free(base);
    }
}

function stringify(value: Value | undefined): string {
    if (value == null) return '';
    if (typeof value === 'string') return value;
    if (typeof value === 'boolean' || typeof value === 'number' || typeof value === 'bigint') return String(value);
    if (value instanceof Date) return value.toISOString();
    throw new TypeError('Unsupported CSV field value');
}

function isRecord(value: unknown): value is Record<string, Value> {
    if (!value || typeof value !== 'object') return false;
    const proto = Object.getPrototypeOf(value);
    return proto === Object.prototype || proto === null;
}

function encodeFields(values: string[], bytes: Uint8Array<ArrayBuffer>, ends: Uint32Array) {
    let pos = 0;
    for (let i = 0; i < values.length; ++i) {
        const s = values[i];
        for (let j = 0; j < s.length; ++j) {
            const c = s.charCodeAt(j);
            if (c >= 128) {
                // Switch the batch to one bulk encode. A dangling high surrogate
                // must not combine with the next field's leading low surrogate.
                let units = pos - j;
                for (let k = i; k < values.length; ++k) {
                    const v = values[k];
                    if ((v.charCodeAt(v.length - 1) & 0xfc00) === 0xd800)
                        values[k] = v.slice(0, -1) + '\ufffd';
                    ends[k] = units += v.length;
                }
                return encoder.encodeInto(values.join(''), bytes).written;
            }
            bytes[pos++] = c;
        }
        ends[i] = pos;
    }
    return pos;
}

function serialize(wasm: Module, rows: Rows, config: WriteOptions = {}) {
    const { delimiter, quote, header } = options(config, false);
    if (!Array.isArray(rows)) throw new TypeError('Expected an array of CSV rows');
    const keys = isRecord(rows[0]) ? Object.keys(rows[0]) : undefined;
    if (keys && !keys.length) throw new TypeError('Expected nonempty records');
    wasm._begin_write();
    const values: string[] = [];
    const widths = new Uint32Array(4096);
    for (let first = keys && header ? -1 : 0; first < rows.length; first += widths.length) {
        const count = Math.min(widths.length, rows.length - first);
        values.length = 0;
        let chars = 0;
        for (let i = 0; i < count; ++i) {
            const index = first + i;
            const row = index < 0 ? keys : rows[index];
            const record = keys && index >= 0;
            if (record ? !isRecord(row) || Object.keys(row).length !== keys.length : !Array.isArray(row))
                throw new TypeError('Expected consistent arrays or records');
            const width = widths[i] = record ? keys.length : row.length;
            if (!width) throw new TypeError('Expected at least one field per CSV row');
            for (let j = 0; j < width; ++j) {
                if (record && !Object.hasOwn(row, keys[j])) throw new TypeError('Inconsistent record keys');
                const s = stringify(record ? row[keys[j]] : row[j]);
                chars += s.length;
                values.push(s);
            }
        }
        const base = allocate(wasm, (count + values.length) * 4 + chars * 3);
        try {
            const endsPtr = base + count * 4;
            const data = endsPtr + values.length * 4;
            const heap = wasm.HEAPU8;
            new Uint32Array(heap.buffer, base, count).set(widths.subarray(0, count));
            const ends = new Uint32Array(heap.buffer, endsPtr, values.length);
            const bytes = encodeFields(values, heap.subarray(data, data + chars * 3), ends);
            if (bytes !== chars && !wasm._convert_offsets(data, bytes, endsPtr, values.length, true))
                throw new TypeError('Invalid UTF-16 field boundary');
            wasm._write_batch(data, endsPtr, base, count, bytes, delimiter, quote);
        } finally {
            wasm._free(base);
        }
    }
    const ptr = wasm._written();
    return wasm.HEAPU8.subarray(ptr, ptr + wasm._written_size());
}

/** Create an independent CSV engine. File workers start lazily. */
export async function createCSV(): Promise<CSV> {
    const wasm = await loadWasm();
    let pool = new Pool();
    let busy = false;
    function enter() {
        if (busy) throw new Error('CSV instance is busy. Wait for the pending operation or use a separate instance.');
        busy = true;
    }
    function render<T>(rows: Rows, config: WriteOptions | undefined, consume: (bytes: Uint8Array<ArrayBuffer>) => T) {
        enter();
        try { return consume(serialize(wasm, rows, config)); }
        finally { busy = false; }
    }
    async function parseFile(input: Blob | string | URL, config: FileOptions = {}) {
        enter();
        const activePool = pool;
        try {
            validateOptions(config);
            const { workers, ...rest } = config;
            const settings = options(rest, true);
            if (workers !== undefined && (!Number.isInteger(workers) || workers < 1 || workers > 32))
                throw new RangeError('workers must be an integer from 1 to 32');
            async function read(file: Source) {
                const count = workers ?? automaticWorkers(file.size);
                // Do not recreate disposed threads after an asynchronous file open.
                if (activePool === pool && count > 1 && (threads || typeof Worker !== 'undefined') && file.size >= 32768) {
                    const result = await pool.parse(file, settings, count);
                    if (result) return result;
                    // On Windows, concurrent reads can move the file cursor.
                    // Retry on the same handle from an explicit offset of zero.
                    if (!(file instanceof Blob)) return parse(wasm, await readSlice(file, 0, file.size), settings);
                }
                const bytes = file instanceof Blob ? await file.arrayBuffer() : await file.handle.readFile();
                return parse(wasm, bytes, settings);
            }

            if (input instanceof Blob) return await read(input);
            if (!threads) throw new TypeError('parseFile requires Node.js. Use parse(blob) in browsers.');
            const handle = await process.getBuiltinModule('node:fs/promises').open(input, 'r');
            try {
                const before = await handle.stat();
                const rows = await read({ handle, size: before.size });
                const after = await handle.stat();
                if (after.size !== before.size || after.mtimeMs !== before.mtimeMs)
                    throw new Error('CSV file changed during parsing');
                return rows;
            } finally {
                await handle.close();
            }
        } finally { busy = false; }
    }
    return {
        parseFile: parseFile as CSV['parseFile'],
        dispose() {
            pool.dispose();
            pool = new Pool();
        },
        parse: ((input: Input | Blob, config: FileOptions = {}) => {
            if (input instanceof Blob) return parseFile(input, config);
            enter();
            try { return parse(wasm, input, options(config, true)); }
            finally { busy = false; }
        }) as CSV['parse'],
        unparse: (rows, config) => render(rows, config, bytes => decoder.decode(bytes)),
        toBlob: (rows, config) => render(rows, config, bytes => new Blob([bytes], { type: 'text/csv;charset=utf-8' })),
        async writeTo(file, rows, config) {
            enter();
            try {
                const bytes = serialize(wasm, rows, config);
                const stream = await file.createWritable();
                try {
                    await stream.write(bytes);
                    await stream.close();
                } catch (error) {
                    try { await stream.abort(); } catch { /* preserve original failure */ }
                    throw error;
                }
            } finally { busy = false; }
        },
    };
}
