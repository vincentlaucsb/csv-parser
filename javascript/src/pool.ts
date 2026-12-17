import { readSlice, Result, threads, type Batch, type Config, type Source } from './engine.js';

export type Job<T = Blob | ArrayBuffer> = {
    file: T; last: boolean; from: number; to: number; exact: boolean; config: Config; clone: boolean;
};
export type Reply = {
    start: number; end: number; batches: Batch[]; rows?: Result['rows'];
    stats: Record<string, number>;
};
type Outcome = Reply | { error: Error } | { failed: true };
const decoder = new TextDecoder('utf-8', { fatal: true, ignoreBOM: true });

// Only the standalone build supplies this function.
declare const __quailWorkerSource: () => string;

class Slot {
    private readonly node?: import('node:worker_threads').Worker;
    private readonly web?: Worker;
    private resolve?: (reply: Outcome) => void;
    private failed = false;
    private blobURL?: string;

    constructor() {
        const fail = () => {
            this.failed = true;
            this.resolve?.({ failed: true });
        };
        const source = typeof __quailWorkerSource === 'function' ? __quailWorkerSource() : undefined;
        if (threads) {
            const url = source ? new URL('data:text/javascript,' + encodeURIComponent(source))
                : new URL('./worker.js', import.meta.url);
            const worker = this.node = new threads.Worker(url, {
                // The file entry point cannot inherit CLI flags such as --input-type.
                execArgv: [],
            });
            worker.on('message', reply => this.resolve?.(reply));
            worker.on('error', fail).on('exit', fail).on('messageerror', fail);
            worker.unref();
        } else {
            if (source) this.blobURL = URL.createObjectURL(new Blob([source], { type: 'text/javascript' }));
            let worker: Worker;
            try {
                worker = this.web = new Worker(this.blobURL ?? new URL('./worker.js', import.meta.url), { type: 'module' });
            } catch (error) {
                if (this.blobURL) URL.revokeObjectURL(this.blobURL);
                throw error;
            }
            worker.onmessage = event => this.resolve?.(event.data);
            worker.onerror = event => { event.preventDefault(); fail(); };
            worker.onmessageerror = fail;
        }
    }

    request(job: Job<Source>) {
        return new Promise<Outcome>(resolve => {
            if (this.failed) return resolve({ failed: true });
            const timer = setTimeout(() => finish({ failed: true }), 30000);
            const finish = (reply: Outcome) => {
                clearTimeout(timer);
                this.resolve = undefined;
                this.node?.unref();
                resolve(reply);
            };
            this.resolve = finish;
            const node = this.node;
            if (node) {
                // fs.openAsBlob() is not cloneable. Transfer only this range and
                // overlap, even when a speculative retry needs a different start.
                node.ref();
                readSlice(job.file, job.from, job.to).then(buffer => {
                    if (this.resolve !== finish) return; // disposed during the read
                    try { node.postMessage({ ...job, file: buffer }, [buffer]); }
                    catch { finish({ failed: true }); }
                }, error => finish({ error }));
            } else {
                try { this.web!.postMessage(job); }
                catch { finish({ failed: true }); }
            }
        });
    }

    close() {
        this.failed = true;
        this.resolve?.({ failed: true });
        this.web?.terminate();
        if (this.blobURL) URL.revokeObjectURL(this.blobURL);
        void this.node?.terminate();
    }
}

/** One outstanding slice per worker. The calling thread orders completions and
 * feeds each worker its next slice before materializing the preceding one. */
export class Pool {
    private slots: Slot[] = [];
    // Internal controls for the Chromium comparison. Never part of the public API.
    constructor(private clone = false, private trace?: Record<string, number>[]) {}
    dispose() {
        for (const slot of this.slots) slot.close();
        this.slots = [];
    }
    async parse(file: Source, config: Config, count: number) {
        const chunks = Math.max(Math.ceil(file.size / 1_500_000), Math.min(count, Math.floor(file.size / 16384)));
        const size = Math.ceil(file.size / chunks);
        const output = new Result();
        const queue: ReturnType<typeof schedule>[] = [];
        const schedule = (slot: Slot, index: number, start?: number, end = (index + 1) * size) => {
            const from = start ?? index * size;
            const to = Math.min(file.size, end);
            const sent = performance.timeOrigin + performance.now();
            const pending = slot.request({ file, from, to, last: to === file.size, config,
                exact: !from || start !== undefined, clone: this.clone })
                .then(reply => ({ reply, received: performance.timeOrigin + performance.now() }));
            return { slot, index, sent, pending, to };
        };
        let complete = false;
        try {
            count = Math.min(count, chunks);
            while (this.slots.length > count) this.slots.pop()!.close();
            try {
                while (this.slots.length < count) this.slots.push(new Slot());
            } catch { return; }
            for (let i = 0; i < count; ++i) queue.push(schedule(this.slots[i], i));
            let expected = 0;
            while (queue.length) {
                const { slot, index, sent, pending, to } = queue.shift()!;
                let { reply, received } = await pending;
                if ('failed' in reply) return;
                // A long record may have consumed entire intervening slices.
                if (to <= expected) {
                    if (index + count < chunks) queue.push(schedule(slot, index + count));
                    continue;
                }
                let retries = 0, end = to;
                // Only errors from a proven start are authoritative. Re-read from
                // that byte on mismatch and grow geometrically for oversized rows.
                if (index && ('error' in reply || reply.start !== expected)) {
                    ({ reply, received } = await schedule(slot, index, expected).pending);
                    retries++;
                }
                while (!('error' in reply || 'failed' in reply) && reply.end <= expected && end < file.size) {
                    end = Math.min(file.size, end + (end - expected) * 2);
                    if (file.size - end <= 8192) end = file.size;
                    ({ reply, received } = await schedule(slot, index, expected, end).pending);
                    retries++;
                }
                if ('error' in reply) throw reply.error;
                if ('failed' in reply || reply.end <= expected) return;
                expected = reply.end;
                if (index + count < chunks) queue.push(schedule(slot, index + count));
                const begin = performance.now();
                let decode = 0, construct = 0;
                if (reply.rows) {
                    for (const row of reply.rows) output.rows.push(row);
                } else for (const b of reply.batches) {
                    const start = performance.now();
                    const text = decoder.decode(b.bytes);
                    decode += performance.now() - start;
                    const decoded = performance.now();
                    output.append(text, b.widths, b.ends, b.tags, b.numbers, config.header, config.dynamicTyping);
                    construct += performance.now() - decoded;
                }
                const stats = reply.stats;
                this.trace?.push({ ...stats, retries, dispatch: stats.received - sent, delivery: received - stats.sent,
                    orderedWait: performance.timeOrigin + begin - received, decode, construct, assembly: performance.now() - begin - decode - construct });
            }
            complete = expected === file.size;
            if (complete) return output.rows;
        } finally {
            if (!complete) this.dispose();
        }
    }
}
