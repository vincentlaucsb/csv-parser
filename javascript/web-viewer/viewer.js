import { grid } from './grid.js';

const byId = id => document.getElementById(id);
const viewport = byId('viewport');
const save = byId('save-file');
const confirmSaved = byId('confirm-saved');
const progress = byId('index-progress');
const rowNumber = byId('row-number');
const settings = byId('file-settings');
const format = new Intl.NumberFormat('en-US', { maximumFractionDigits: 1 }).format;
const separators = { ',': 'Comma', '\t': 'Tab', ';': 'Semicolon', '|': 'Pipe' };

let worker, source, status, started, pending;
let blank = false;
const undo = [];
const redo = [];
const changes = new Map();
const saved = new Map();
const dirty = new Set();
const key = (row, column) => row + ',' + column;
const sheet = grid({
    read: area => worker.postMessage({ type: 'read', ...area }),
    commit,
    canEdit: () => status?.complete,
    changed: (row, column) => changes.has(key(row, column)),
});

function report(message, error = false) {
    const label = byId('viewer-status');
    label.classList.toggle('error', error);
    label.textContent = message;
}

function controls() {
    const { rows, columns, complete } = status;
    const total = format(rows);
    byId('file-info').textContent = [
        source.size < 1000 ? source.size + ' B' : source.size < 1e6
            ? format(source.size / 1000) + ' kB' : format(source.size / 1e6) + ' MB',
        total + (rows === 1 ? ' row' : ' rows') + (complete ? '' : ' indexed'),
        format(columns) + (columns === 1 ? ' column' : ' columns'),
        separators[status.delimiter],
    ].join(' · ');
    progress.hidden = complete;
    progress.value = status.bytes;
    save.disabled = !complete || viewport.inert;
    byId('undo').disabled = !undo.length || viewport.inert;
    byId('redo').disabled = !redo.length || viewport.inert;
    byId('unsaved').hidden = !dirty.size;
    byId('jump').hidden = !rows || !columns;
    rowNumber.max = rows;
}

function busy(active) {
    if (active) confirmSaved.hidden = true;
    viewport.inert = byId('value-bar').inert = active;
    if (status) controls();
}

function commit(edit, advance = false, from) {
    pending = { edit, advance, from };
    const { row, column, before, after } = edit;
    busy(true);
    worker.postMessage({ type: 'edit', row, column, value: from === undo ? before : after });
}

function edited({ row, column, value, changed }) {
    const { edit, advance, from } = pending;
    pending = null;
    if (from) from.pop();
    else redo.length = 0;
    const history = from === undo ? redo : undo;
    history.push(edit);
    if (history.length > 100) history.shift();
    const cell = key(row, column);
    if (changed) changes.set(cell, value);
    else changes.delete(cell);
    if (changes.get(cell) === saved.get(cell)) dirty.delete(cell);
    else dirty.add(cell);
    busy(false);
    sheet.update(row, column, value, advance);
    report(dirty.size ? 'Save a copy to keep your edits.' : 'No unsaved changes.');
}

function download(blob) {
    const link = document.createElement('a');
    link.download = blank ? source.name : source.name.replace(/(\.(?:csv|tsv|psv|txt))?$/i,
        (_, extension) => '-edited' + (extension || '.csv'));
    link.href = URL.createObjectURL(blob);
    link.click();
    setTimeout(() => URL.revokeObjectURL(link.href), 60000);
    busy(false);
    // A download link can't tell us whether the browser saved the file.
    // Keep a cancelled or failed download covered by the discard prompt.
    confirmSaved.hidden = !dirty.size;
    report(dirty.size ? 'Check your download before marking this copy as saved.' : 'Download requested.');
}

confirmSaved.onclick = () => {
    for (const cell of dirty) {
        if (changes.has(cell)) saved.set(cell, changes.get(cell));
        else saved.delete(cell);
    }
    dirty.clear();
    confirmSaved.hidden = true;
    controls();
    report('No unsaved changes.');
};

function stop() {
    if (worker) {
        worker.onmessage = worker.onerror = null;
        worker.terminate();
    }
    worker = pending = status = null;
    sheet.clear();
    busy(false);
    byId('empty').hidden = false;
    byId('jump').hidden = progress.hidden = confirmSaved.hidden = byId('unsaved').hidden = true;
    byId('file-info').textContent = '';
    save.disabled = byId('undo').disabled = byId('redo').disabled = true;
    changes.clear();
    saved.clear();
    dirty.clear();
    undo.length = redo.length = 0;
}

function receive({ data }) {
    switch (data.type) {
    case 'progress': {
        if (!status && !data.block) {
            stop();
            report('The editor and viewer are from different builds. Close all Quail tabs and reopen the app.', true);
            return;
        }
        status = data.status;
        controls();
        if (data.block) sheet.open(source.name, data.names, status, data.block);
        else sheet.resize(status.rows, status.columns);
        if (!status.complete) {
            worker.postMessage({ type: 'advance' });
        } else {
            const elapsed = ((performance.now() - started) / 1000).toFixed(2);
            report('Indexed in ' + elapsed + ' s. Your file stays on this device.');
        }
        break;
    }
    case 'read':
        sheet.receive(data.block);
        break;
    case 'edit':
        edited(data);
        break;
    case 'download':
        download(data.blob);
        break;
    case 'error':
        if (data.operation === 'open' || data.operation === 'advance') stop();
        else if (data.operation === 'read') sheet.receive(null);
        else {
            pending = null;
            busy(false);
        }
        report(data.message, true);
        break;
    }
}

function canReplace() {
    return (!pending && !dirty.size) || confirm('Discard your unsaved edits?');
}

function load(file, options, newSheet = false) {
    if (!file || !canReplace()) return;
    if (!options) {
        if (!byId('dialect').checkValidity()) {
            settings.open = true;
            byId('dialect').reportValidity();
            return;
        }
        const header = byId('heading').value;
        const delimiter = byId('separator').value;
        options = {
            delimiter: delimiter === 'tab' ? '\t' : delimiter,
            header: header === 'row' ? byId('header-number').valueAsNumber - 1
                : header === 'none' || newSheet ? -1 : 'auto',
        };
    }
    stop();
    started = performance.now();
    source = file;
    blank = newSheet;
    byId('filename').textContent = file.name;
    byId('empty').hidden = true;
    settings.open = false;
    byId('reload').disabled = byId('close-file').disabled = false;
    rowNumber.value = '';
    progress.max = file.size || 1;
    progress.removeAttribute('value');
    progress.hidden = false;
    report('Indexing… Browse and copy now. Editing starts when the index is ready.');
    const url = new URL('./viewer-worker.js', import.meta.url);
    url.search = new URL(import.meta.url).search;
    worker = new Worker(url, { type: 'module' });
    worker.onmessage = receive;
    worker.onerror = () => {
        stop();
        report('The editor stopped. Check your browser’s memory or try a smaller file.', true);
    };
    worker.postMessage({ type: 'open', file, row: 0, column: 0, count: 48, width: 16, options });
}

byId('load-file').onclick = () => byId('local-file').click();
byId('local-file').onchange = event => {
    load(event.target.files[0]);
    event.target.value = '';
};
document.ondragover = event => {
    if (!event.dataTransfer.types.includes('Files')) return;
    event.preventDefault();
    byId('drop').hidden = false;
};
document.ondragleave = event => {
    if (!event.relatedTarget) byId('drop').hidden = true;
};
document.ondrop = event => {
    event.preventDefault();
    byId('drop').hidden = true;
    if (!document.querySelector('dialog[open]')) load(event.dataTransfer.files[0]);
};
byId('heading').onchange = event => {
    const number = byId('header-number');
    number.disabled = number.parentElement.hidden = event.target.value !== 'row';
};
byId('dialect').onsubmit = event => {
    event.preventDefault();
    load(source, undefined, blank);
};
document.addEventListener('click', event => {
    if (!settings.contains(event.target)) settings.open = false;
});
byId('close-file').onclick = () => {
    if (!canReplace()) return;
    stop();
    source = null;
    byId('filename').textContent = 'No file open';
    byId('close-file').disabled = byId('reload').disabled = true;
    report('Your files stay on this device.');
};
byId('jump').onsubmit = event => {
    event.preventDefault();
    sheet.jump(rowNumber.valueAsNumber - 1);
};
byId('undo').onclick = () => commit(undo.at(-1), false, undo);
byId('redo').onclick = () => commit(redo.at(-1), false, redo);
save.onclick = () => {
    busy(true);
    report('Preparing your download…');
    worker.postMessage({ type: 'save' });
};
byId('help').onclick = () => byId('shortcuts').showModal();
byId('new').onclick = () => byId('new-sheet').showModal();
byId('cancel-new').onclick = () => byId('new-sheet').close();
byId('create').onsubmit = event => {
    event.preventDefault();
    const name = byId('new-name').value.trim() || 'untitled.csv';
    const rows = byId('new-rows').valueAsNumber;
    const columns = byId('new-columns').valueAsNumber;
    const line = columns === 1 ? '""' : ','.repeat(columns - 1);
    byId('new-sheet').close();
    const file = new File([(line + '\r\n').repeat(rows)], /\.csv$/i.test(name) ? name : name + '.csv');
    load(file, { delimiter: ',', header: -1 }, true);
};
window.addEventListener('beforeunload', event => {
    if (dirty.size || pending) {
        event.preventDefault();
        event.returnValue = true;
    }
});
document.onkeydown = event => {
    if (document.querySelector('dialog[open]')) return;
    if (event.key === 'Escape') settings.open = false;
    if (!(event.ctrlKey || event.metaKey) || event.altKey) return;
    const key = event.key.toLowerCase();
    if (event.target.matches('input, select, textarea') && key !== 's') return;
    if (key === 'g' && !byId('jump').hidden) {
        event.preventDefault();
        rowNumber.focus();
        rowNumber.select();
        return;
    }
    const action = { z: event.shiftKey ? 'redo' : 'undo', y: 'redo', s: 'save-file', o: 'load-file' }[key];
    if (action) {
        event.preventDefault();
        byId(action).click();
    }
};

byId('sample').onclick = () => load(new File([`Species,Count,Location,Date,Time,Observer,Notes
California quail,7,"Ojai, CA",2026-04-03,06:42,Jo,"Heard a ""chi-ca-go"" call"
Gambel's quail,12,"Tucson, AZ",2026-04-03,07:10,Sam,Dust bath
Mountain quail,3,"Bend, OR",2026-04-04,06:08,Val,"At dawn
by the creek"
Northern bobwhite,5,"Austin, TX",2026-04-05,08:30,Charlie,Under the hedge
Scaled quail,8,"Marfa, TX",2026-04-07,09:12,Charlie,Along the fence
Gambel's quail,2,"Tempe, AZ",2026-04-08,07:27,Sam,Nesting pair
California quail,6,"Santa Barbara, CA",2026-04-09,17:32,Jo,Crossing the trail
Montezuma quail,2,"Sonoita, AZ",2026-04-10,10:04,Sam,In the oak grassland
Mountain quail,4,"Ashland, OR",2026-04-11,07:21,Val,At the trailhead
Northern bobwhite,1,"Bastrop, TX",2026-04-12,08:15,Charlie,Heard only
California quail,11,"Ventura, CA",2026-04-13,16:20,Jo,Under the feeder
Scaled quail,9,"Las Cruces, NM",2026-04-14,06:45,Sam,Running for cover
Mountain quail,5,"Medford, OR",2026-04-15,07:25,Val,At the forest edge
California quail,3,"Montecito, CA",2026-04-17,07:50,Jo,On a garden wall
Gambel's quail,4,"Mesa, AZ",2026-04-18,08:40,Sam,Among the cacti
Northern bobwhite,2,"Waco, TX",2026-04-19,18:12,Charlie,Calling at dusk`], 'quail-sightings.csv'),
    { delimiter: ',', header: 0 });
byId('sample').click();
