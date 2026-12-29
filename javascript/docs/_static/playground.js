const byId = id => document.getElementById(id);
const samples = {
    types: 'code,active,date,mask,id\n007,TrUe,2024-02-29,0xFF,9007199254740993\n042,false,2025-01-01,0x10,',
    quail: 'species,place,count,calling\nCalifornia,"Ojai, CA",7,true\nGambel’s,"Tucson, AZ",12,false\nMountain,"Bend, OR",3,true\nScaled,"Marfa, TX",5,false',
    cities: 'city,country,visits,returning\n"Paris, TX",USA,3,true\nKyoto,Japan,8,false\nLisbon,Portugal,12,true\nMedellín,Colombia,5,false',
    ids: 'zip,orders,shipped\n02108,12,true\n00701,5,false\n00100,,true',
    notes: 'id;note\n1;"First line\nSecond line"\n2;"She said ""hello""; then left."',
    tsv: 'item\tquantity\tprice\nNotebook\t2\t5.50\nPencil\t10\t0.75',
};
const input = byId('source');
const output = byId('output');
const status = byId('status');
const copy = byId('copy');
const formats = [...byId('formats').querySelectorAll('button')];
const limit = 256 * 1024;
let engine;
let fileBytes;
let format = 'Table';
let result;
let revision = 0;
let timer;
let copyTimer;

function message(text, error = false) {
    status.textContent = text;
    status.classList.toggle('error', error);
}

function tooLarge() {
    message('The playground takes up to 256 KiB. ', true);
    const link = document.createElement('a');
    link.href = '../web-viewer/';
    link.textContent = 'Open a larger file in the viewer.';
    status.append(link);
}

function clearOutput() {
    result = undefined;
    output.replaceChildren();
    copy.disabled = true;
}

function element(tag, text) {
    const node = document.createElement(tag);
    node.textContent = text;
    return node;
}

function tableFor(rows) {
    const table = document.createElement('table');
    const records = !Array.isArray(rows[0]);
    const keys = records ? Object.keys(rows[0]) : null;
    const width = Math.min(30, result.columns);
    const titles = table.createTHead().insertRow();
    for (let i = 0; i < width; i++) {
        const th = element('th', keys ? keys[i] : 'Column ' + (i + 1));
        th.scope = 'col';
        titles.append(th);
    }
    const body = table.createTBody();
    for (const row of rows.slice(0, 100)) {
        const tr = body.insertRow();
        for (let i = 0; i < width; i++) {
            const value = row[keys ? keys[i] : i];
            const cell = tr.insertCell();
            if (value === undefined) {
                cell.textContent = '—';
                cell.title = 'Missing field';
            } else {
                cell.textContent = typeof value === 'bigint' ? value + 'n'
                    : value instanceof Date ? value.toJSON() ?? 'Invalid Date' : String(value);
                cell.title = value === null ? 'null' : value instanceof Date ? 'Date' : typeof value;
                if (typeof value !== 'string') cell.className = 'typed';
            }
        }
    }
    return table;
}

function copyLabel() {
    copy.textContent = format === 'CSV output' ? 'Copy CSV' : 'Copy JSON';
}

function display() {
    clearTimeout(copyTimer);
    copyLabel();
    if (!result) return;
    output.replaceChildren();
    if (format === 'CSV output' && result.writeError) {
        output.append(element('p', 'Cannot write CSV. ' + result.writeError));
        copy.disabled = true;
        return;
    }
    if (format === 'Table') {
        output.append(result.rows.length ? tableFor(result.rows) : element('p', 'No data rows'));
    } else {
        output.append(element('pre', format === 'JSON' ? result.json : result.csv));
    }
    copy.disabled = false;
}

function typingOptions() {
    const mode = byId('typing').value;
    byId('policy').hidden = mode !== 'custom';
    if (mode !== 'custom') return mode === 'papaparse' ? mode : mode === 'native';
    const enabled = byId('numbers').checked;
    for (const id of ['large', 'zeros', 'hex']) byId(id).disabled = !enabled;
    return {
        number: enabled && {
            largeIntegers: byId('large').value,
            preserveLeadingZeros: byId('zeros').checked,
            hex: byId('hex').checked,
        },
        boolean: byId('booleans').checked,
        date: byId('dates').checked,
        empty: byId('empty').value,
    };
}

function parse() {
    clearOutput();
    const delimiter = byId('delimiter').value;
    const settings = {
        delimiter: delimiter === 'tab' ? '\t' : delimiter,
        quoteChar: byId('quote').value,
        header: byId('header').checked,
        dynamicTyping: typingOptions(),
    };
    byId('snippet').textContent = [
        "import { createCSV } from 'quail-csv/single';",
        'const csv = await createCSV();',
        'const rows = csv.parse(input, ' + JSON.stringify(settings, null, 2) + ');',
    ].join('\n');
    if (!engine) return message('Loading WebAssembly…');
    if (!fileBytes && new Blob([input.value]).size > limit) return tooLarge();
    try {
        // A textarea normalizes CRLF and CR even inside quoted fields.
        // Preserve original bytes until the user edits the displayed text.
        const rows = engine.parse(fileBytes ?? input.value, settings);
        const keys = settings.header ? Object.keys(rows[0] ?? {}) : null;
        // JSON repeats every header for every row. A small CSV with one
        // long key and many blank rows can otherwise expand to gigabytes.
        if (keys && JSON.stringify(keys).length * rows.length > 4 * 1024 * 1024)
            throw new Error('Repeated JSON keys exceed 4 MiB. Shorten the header or turn off Header row.');
        const columns = keys ? keys.length
            : rows.reduce((max, row) => Math.max(max, row.length), 0);
        const json = JSON.stringify(rows, (_, value) => typeof value === 'bigint' ? String(value) : value, 2);
        result = { rows, columns, json };
        // A parsed date may be invalid. Keep the table and JSON available
        // even if the writer cannot convert that date to an ISO string.
        try {
            result.csv = engine.unparse(rows, { delimiter: settings.delimiter, quoteChar: settings.quoteChar });
        } catch (error) {
            result.writeError = error.message;
        }
        display();
        message(rows.length + (rows.length === 1 ? ' row' : ' rows') + ' · ' +
            columns + (columns === 1 ? ' column' : ' columns') + ' · WebAssembly');
    } catch (error) {
        clearOutput();
        message(error.message, true);
    }
}

function update(delay = 0) {
    revision++;
    clearTimeout(timer);
    if (!delay) return parse();
    clearOutput();
    message('Parsing…');
    timer = setTimeout(parse, delay);
}

function sample(name) {
    fileBytes = undefined;
    input.value = samples[name];
    byId('example').value = name;
    byId('delimiter').value = name === 'tsv' ? 'tab' : name === 'notes' ? ';' : ',';
    byId('quote').value = '"';
    byId('header').checked = true;
    byId('typing').value = name === 'ids' ? 'off' : 'native';
    for (const field of byId('policy').querySelectorAll('input, select')) {
        if (field.type === 'checkbox') field.checked = field.defaultChecked;
        else field.selectedIndex = 0;
    }
    update();
}

byId('example').onchange = event => sample(event.target.value);
byId('reset').onclick = () => sample('quail');
input.oninput = () => {
    fileBytes = undefined;
    byId('example').value = 'custom';
    update(120);
};
for (const id of ['header', 'typing', 'delimiter', 'quote']) byId(id).onchange = () => update();
byId('policy').onchange = () => update();
for (const button of formats) {
    button.onclick = () => {
        format = button.textContent;
        for (const option of formats) option.setAttribute('aria-pressed', String(option === button));
        display();
    };
}
copy.onclick = async () => {
    try {
        await navigator.clipboard.writeText(format === 'CSV output' ? result.csv : result.json);
        copy.textContent = 'Copied!';
    } catch {
        copy.textContent = 'Copy blocked';
    }
    clearTimeout(copyTimer);
    copyTimer = setTimeout(copyLabel, 1800);
};

byId('open').onclick = () => byId('file').click();
byId('file').onchange = async event => {
    const file = event.target.files[0];
    if (!file) return;
    event.target.value = '';
    const request = ++revision;
    clearTimeout(timer);
    clearOutput();
    if (file.size > limit) return tooLarge();
    try {
        const bytes = await file.arrayBuffer();
        if (request !== revision) return;
        input.value = new TextDecoder('utf-8', { fatal: true }).decode(bytes);
        fileBytes = bytes;
        byId('example').value = 'custom';
        byId('delimiter').value = file.name.toLowerCase().endsWith('.tsv') ? 'tab' : ',';
        update();
    } catch {
        if (request === revision) message('Could not read this file as UTF-8.', true);
    }
};

sample('quail');
try {
    const { createCSV } = await import('./index.js');
    engine = await createCSV();
    parse();
} catch (error) {
    clearTimeout(timer);
    for (const control of byId('csv-lab').querySelectorAll('button, input, select, textarea'))
        control.disabled = true;
    message('Could not load WebAssembly. ' + error.message, true);
}
