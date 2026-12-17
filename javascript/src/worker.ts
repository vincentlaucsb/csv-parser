import { allocate, loadWasm, overlap, readSlice, Result, threads, type Batch } from './engine.js';
import type { Job, Reply } from './pool.js';
import type { Module } from './simd.mjs';

const decoder = new TextDecoder('utf-8', { fatal: true, ignoreBOM: true });
const port = threads?.parentPort;

function send(message: unknown, transfer: ArrayBuffer[] = []) {
    if (port) port.postMessage(message, transfer);
    else postMessage(message, { transfer });
}

async function run(wasm: Module, job: Job) {
    const { file, from, to, exact, config, clone } = job;
    const { delimiter, quote, dynamicTyping, header } = config;
    const t = performance.now();
    const bytes = new Uint8Array(file instanceof ArrayBuffer ? file : await readSlice(file, from, to));
    const read = performance.now();
    const base = allocate(wasm, bytes.length);
    try {
        wasm.HEAPU8.set(bytes, base);
        const copied = performance.now();
        // Include the LF when an overlap ends on the CR of a CRLF pair.
        const extent = (at: number) => at + Number(bytes[at - 1] === 13 && bytes[at] === 10);
        const start = exact ? 0 : wasm._predict(base, extent(overlap), delimiter, quote);
        let cursor = start;
        if (!from && bytes[0] === 239 && bytes[1] === 187 && bytes[2] === 191) cursor += 3;
        let limit = to - from;
        let extra = job.last ? 0 : extent(limit + overlap) - limit;
        // Keep both halves of a split CRLF in the same scan.
        if (extra && extent(limit) !== limit) { --limit; ++extra; }
        const batches: Batch[] = [];
        const transfers: ArrayBuffer[] = [];
        const output = clone ? new Result() : undefined;
        let scan = performance.now() - copied, offsets = 0, pack = 0;
        let first = !from && header;
        while (cursor < limit) {
            const time = performance.now();
            const ptr = wasm._scan(base + cursor, limit - cursor, delimiter, quote, dynamicTyping, first, extra);
            if (!ptr) throw new SyntaxError('Malformed or unterminated CSV quote near byte ' + (from + cursor));
            const memory = wasm.HEAPU8.buffer;
            const [used, count, fields, length, w, e, tags, nums, doubles, next] = new Uint32Array(memory, ptr, 10);
            const scanned = performance.now();
            scan += scanned - time;
            if (count) {
                first = false;
                if (!wasm._worker_offsets(base + cursor, length, e, fields))
                    throw new TypeError('Invalid UTF-8 field boundary');
                const converted = performance.now();
                offsets += converted - scanned;
                // Unlike the synchronous zero-copy views, every transmitted
                // array needs an exact length and an independent backing store.
                const view = new Uint8Array(memory, base + cursor, length);
                const widths = new Uint32Array(memory, w, count);
                const ends = new Uint32Array(memory, e, fields);
                const types = new Uint8Array(memory, tags, dynamicTyping ? fields : 0);
                const numbers = new Float64Array(memory, nums, doubles);
                if (output) {
                    output.append(decoder.decode(view), widths, ends, types, numbers, false, dynamicTyping);
                } else {
                    const batch = { bytes: view.slice(), widths: widths.slice(), ends: ends.slice(),
                        tags: types.slice(), numbers: numbers.slice() };
                    batches.push(batch);
                    for (const v of Object.values(batch)) transfers.push(v.buffer);
                }
                pack += performance.now() - converted;
            }
            if (next || !used) {
                // The compacted fields of an unfinished row may have overwritten
                // its raw prefix. Restore it before replaying to the validated cut.
                limit = cursor + next;
                extra = 0;
                if (next > used) wasm.HEAPU8.set(bytes.subarray(cursor + used, limit), base + cursor + used);
            }
            cursor += used;
        }
        // Consuming just the BOM is not progress. Retry an incomplete
        // header from byte zero so its fields are always kept as strings.
        if (first) cursor = 0;
        const reply: Reply = { start: from + start, end: from + cursor, batches, rows: output?.rows,
            stats: { read: read - t, copy: copied - read, scan, offsets, pack, heap: wasm.HEAPU8.byteLength,
                received: performance.timeOrigin + t, sent: performance.timeOrigin + performance.now() } };
        send(reply, transfers);
    } finally {
        wasm._free(base);
    }
}

const ready = loadWasm().catch(() => undefined);
function receive(data: Job) {
    ready.then(wasm => wasm ? run(wasm, data) : send({ failed: true }))
        .catch(error => send({ error }));
}
if (port) port.on('message', receive);
else onmessage = event => receive(event.data);
