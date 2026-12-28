import initialize, { type EditorModule } from './editor_wasm.mjs';

export interface EditorOptions {
    /** Treat the first record as column names. Defaults to true. */
    header?: boolean;
    delimiter?: string;
    quoteChar?: string;
}

export interface PreparedSave {
    /** A standalone snapshot suitable for transfer to a host. */
    bytes: Uint8Array<ArrayBuffer>;
    /** Adopt this snapshot only if the write succeeded and no edits intervened. */
    finish(success: boolean): boolean;
}

/** Counts apply to the current phase only. */
export interface SaveProgress {
    readonly phase: 'indexing' | 'writing' | 'reindexing';
    readonly unit: 'bytes' | 'rows';
    readonly completed: number;
    readonly total: number;
}

export interface Document {
    /** Names discovered so far. Read again after advancing the index. */
    readonly columns: string[];
    readonly availableRows: number;
    /** Byte counts for the current source, independent of pending edits. */
    readonly indexedBytes: number;
    readonly sourceBytes: number;
    readonly complete: boolean;
    advance(count: number): void;
    /** Complete indexing and return the exact count. */
    nRows(): number;
    readRows(offset: number, count: number): string[][];
    setCell(row: number, column: number, value: string): void;
    insertRow(index: number, cells: readonly string[]): void;
    deleteRow(row: number): void;
    moveRow(from: number, to: number): void;
    swapRows(first: number, second: number): void;
    insertColumn(index: number, name: string, value?: string): void;
    renameColumn(index: number, name: string): void;
    deleteColumn(index: number): void;
    prepareSave(): PreparedSave;
    /** Yield between batches so a host can poll saveProgress. */
    prepareSaveAsync(): Promise<PreparedSave>;
    /** Latest snapshot during asynchronous preparation, otherwise undefined. */
    readonly saveProgress: SaveProgress | undefined;
    toUint8Array(): Uint8Array<ArrayBuffer>;
    dispose(): void;
}

function check(error: string) {
    if (error) throw new Error(error);
}

function index(n: number) {
    if (!Number.isSafeInteger(n) || n < 0 || n > 0x7fffffff)
        throw new RangeError('Expected a nonnegative WASM32 index or count');
    return n;
}

function text(s: string) {
    if (typeof s !== 'string') throw new TypeError('Expected a string');
    return s;
}

function session(module: EditorModule): Document {
    let active: EditorModule | undefined = module;
    let pending: object | undefined;
    let progress: SaveProgress | undefined;
    function live() {
        if (!active) throw new Error('DataFrame is closed');
        if (active.saveCheckpoint) throw new Error('Save preparation in progress');
        return active;
    }
    function discard() {
        if (pending) live().finish(false);
        pending = undefined;
    }
    function edited(error: string) {
        check(error);
        discard();
    }
    function snapshot(wasm: EditorModule): PreparedSave {
        const token = pending = {};
        try {
            return {
                bytes: wasm.FS.readFile(wasm.outputPath()),
                finish(success) {
                    if (pending !== token) return false;
                    pending = undefined;
                    live().finish(success === true);
                    return success === true;
                },
            };
        } catch (error) {
            discard();
            throw error;
        }
    }

    return {
        get availableRows() { return live().availableRows(); },
        get indexedBytes() { return live().indexedBytes(); },
        get sourceBytes() { return live().sourceBytes(); },
        get complete() { return live().complete(); },
        get columns() { return live().columns(); },
        advance(count) { check(live().advance(index(count))); },
        nRows() {
            const result = live().countRows();
            if (typeof result === 'string') throw new Error(result);
            return result;
        },
        readRows(offset, count) {
            const rows = live().readRows(index(offset), index(count));
            if (typeof rows === 'string') throw new Error(rows);
            return rows;
        },
        setCell(row, column, value) { edited(live().setCell(index(row), index(column), text(value))); },
        insertRow(row, cells) {
            if (!Array.isArray(cells)) throw new TypeError('Expected a row of strings');
            for (const value of cells) text(value);
            edited(live().insertRow(index(row), cells));
        },
        deleteRow(row) { edited(live().deleteRow(index(row))); },
        moveRow(from, to) { edited(live().moveRow(index(from), index(to))); },
        swapRows(first, second) { edited(live().swapRows(index(first), index(second))); },
        insertColumn(column, name, value = '') {
            edited(live().insertColumn(index(column), text(name), text(value)));
        },
        renameColumn(column, name) { edited(live().renameColumn(index(column), text(name))); },
        deleteColumn(column) { edited(live().deleteColumn(index(column))); },
        prepareSave() {
            discard();
            const wasm = live();
            check(wasm.prepare(false));
            return snapshot(wasm);
        },
        get saveProgress() { return progress; },
        async prepareSaveAsync() {
            discard();
            const wasm = live();
            const phases = ['indexing', 'writing', 'reindexing'] as const;
            let lastYield = 0;
            wasm.saveCheckpoint = (stage, completed, total) => {
                if (!active) return false;
                const phase = phases[stage];
                const now = performance.now();
                if (progress?.phase === phase && now - lastYield < 16) return false;
                lastYield = now;
                progress = Object.freeze({ phase, completed, total, unit: phase === 'writing' ? 'rows' : 'bytes' });
                return true;
            };
            try {
                check(await wasm.prepare(true));
            } finally {
                wasm.saveCheckpoint = undefined;
                progress = undefined;
                if (!active) wasm.closeFrame();
            }
            return snapshot(live());
        },
        toUint8Array() {
            const wasm = live();
            check(wasm.serialize());
            try { return wasm.FS.readFile('/snapshot.csv'); }
            finally { wasm.FS.unlink('/snapshot.csv'); }
        },
        dispose() {
            pending = undefined;
            // A suspended save owns the WASM stack until preparation returns.
            if (active && !active.saveCheckpoint) active.closeFrame();
            active = undefined;
        },
    };
}

/** Open a private byte snapshot. Use in a worker for interactive applications. */
export async function openDocument(input: string | Uint8Array | ArrayBuffer,
    options: EditorOptions = {}): Promise<Document> {
    const { delimiter = ',', quoteChar = '"', header = true } = options;
    if (typeof header !== 'boolean') throw new TypeError('Expected a boolean header option');
    for (const c of [delimiter, quoteChar]) {
        if (typeof c !== 'string' || !/^[\x01-\x09\x0b\x0c\x0e-\x7f]$/.test(c))
            throw new TypeError('Expected one non-newline ASCII character');
    }
    if (delimiter === quoteChar) throw new TypeError('Delimiter and quote must be different');
    const bytes = typeof input === 'string' ? new TextEncoder().encode(input)
        : input instanceof ArrayBuffer ? new Uint8Array(input) : input;
    if (!(bytes instanceof Uint8Array)) throw new TypeError('Expected text or bytes');
    const wasm = await initialize();
    wasm.FS.writeFile('/input.csv', bytes);
    check(wasm.openFrame(delimiter.charCodeAt(0), quoteChar.charCodeAt(0), header));
    return session(wasm);
}

// Compatibility exports share the same factory and document type.
export { openDocument as openDataFrame };
export type IndexedDataFrame = Document;
