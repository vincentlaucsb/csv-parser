import { openEditor } from './viewer-engine.js';

let editor;

function readBlock({ row, column, count, width }) {
    return { row, column, width, rows: editor.read(row, count, column, width) };
}

// One worker per file. Yield between batches so a scroll request or an
// edit doesn't get stuck behind the rest of a million-row scan.
self.onmessage = async ({ data }) => {
    try {
        switch (data.type) {
        case 'open': {
            editor = await openEditor(data.file, data.options);
            const status = editor.advance(data.count);
            postMessage({ type: 'progress', status, names: editor.names, block: readBlock(data) });
            break;
        }
        case 'advance':
            postMessage({ type: 'progress', status: editor.advance(32768) });
            break;
        case 'read':
            postMessage({ type: 'read', block: readBlock(data) });
            break;
        case 'edit':
            postMessage({
                ...data,
                changed: editor.setCell(data.row, data.column, data.value),
            });
            break;
        case 'save':
            postMessage({ type: 'download', blob: await editor.save() });
            break;
        }
    } catch (error) {
        postMessage({ type: 'error', operation: data.type, message: error.message });
    }
};
