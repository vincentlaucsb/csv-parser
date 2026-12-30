function checked(result) {
    if (result instanceof Error) throw result;
    return result;
}

export async function openEditor(file, { delimiter = 'auto', header = 0 } = {}) {
    if (file.size >= 2 ** 32) throw new RangeError('The browser editor needs a file under 4 GiB.');
    if (header !== 'auto' && (!Number.isInteger(header) || header < -1 || header > 0x7fffffff))
        throw new RangeError('Invalid CSV header row.');
    if (!['auto', ',', '\t', ';', '|'].includes(delimiter)) throw new RangeError('Invalid delimiter.');

    // Use the same i8x16.splat probe as Quail. Only load the writer on save.
    const simd = WebAssembly.validate(new Uint8Array([
        0,97,115,109,1,0,0,0,1,5,1,96,0,1,123,3,2,1,0,10,8,1,6,0,65,0,253,15,11,
    ]));
    const module = simd ? await import('./editor-simd.mjs') : await import('./editor.mjs');
    const engine = await module.default();
    const { FS, WORKERFS } = engine;
    FS.mkdir('/input');
    FS.mount(WORKERFS, { blobs: [{ name: 'data', data: file }] }, '/input');
    const decoder = new TextDecoder('utf-8', { fatal: true, ignoreBOM: true });
    function decode(spans) {
        const rows = [];
        const heap = engine.HEAPU8;
        let cursor = 0;
        try {
            while (cursor < spans.length) {
                const row = new Array(spans[cursor++]);
                for (let i = 0; i < row.length; i++) {
                    const start = spans[cursor++];
                    row[i] = decoder.decode(heap.subarray(start, start + spans[cursor++]));
                }
                rows.push(row);
            }
            return rows;
        } catch (error) {
            // Let C++ release the page before we throw.
            return error;
        }
    }

    const [names] = checked(engine.openEditor(delimiter === 'auto' ? 0 : delimiter.charCodeAt(0),
        header === 'auto' ? -2 : header, decode));
    const advance = count => checked(engine.advance(count));
    const read = (offset, count, firstColumn = 0, columnLimit = 0xffffffff) =>
        checked(engine.readRows(offset, count, firstColumn, columnLimit, decode));
    const edits = new Map();
    function setCell(row, column, value) {
        const edit = checked(engine.setCell(row, column, value));
        // The native index grows short rows when we fill a missing field.
        // Clearing it again should restore the original shape on disk.
        const changed = edit.changed && (column < edit.width || value !== '');
        const columns = edits.get(row)?.columns ?? new Set();
        if (changed) columns.add(column);
        else columns.delete(column);
        if (columns.size) edits.set(row, { ...edit, columns });
        else edits.delete(row);
        return changed;
    }

    let csv;
    async function save() {
        const { complete, delimiter } = advance(0);
        if (!complete) throw new Error('Wait for the index to finish before saving.');
        // Unchanged slices still need the original file at download time.
        // Catch a missing or replaced file before handing it to the browser.
        try {
            await file.slice(0, 1).arrayBuffer();
        } catch {
            throw new Error('Can’t read the original file. Check if it was moved or changed.');
        }
        if (edits.size && !csv) {
            const { createCSV } = await import('./index.js');
            csv = await createCSV();
        }
        // Use the original file for every clean span, including the preamble,
        // BOM and individual line endings. Quail rewrites just the dirty rows.
        const parts = [];
        let offset = 0;
        for (const row of [...edits.keys()].sort((a, b) => a - b)) {
            const { start, end, width } = edits.get(row);
            const [fields] = read(row, 1);
            while (fields.length > width && fields.at(-1) === '') fields.pop();
            const record = csv.unparse([fields], { delimiter });
            parts.push(file.slice(offset, start), record);
            offset = end;
        }
        parts.push(file.slice(offset));
        return new Blob(parts, { type: 'text/csv;charset=utf-8' });
    }

    return { names, advance, read, setCell, save };
}
