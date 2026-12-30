import { ScrollAxis } from './scroll.js';

const byId = id => document.getElementById(id);
const viewport = byId('viewport');
const dialog = byId('edit-cell');
const field = byId('cell-value');
const edit = byId('edit');
const format = new Intl.NumberFormat('en-US').format;
const headerHeight = 40;
const gutter = 84;
const rowHeight = 38;
const rowBuffer = 12;
const columnBuffer = 3;

function letter(column) {
    let text = '';
    for (let index = column + 1; index; index = Math.floor((index - 1) / 26))
        text = String.fromCharCode(65 + (index - 1) % 26) + text;
    return text;
}

export function grid({ read, commit, changed, canEdit }) {
    const vertical = new ScrollAxis(viewport, false, 5);
    const horizontal = new ScrollAxis(viewport, true, 2);
    let selected, initial, block, table, cursor, painted;
    let names = [];
    let reading = false;
    const label = column => names[column] || letter(column);
    const excerpt = value => value.length > 160 ? value.slice(0, 160) + '…' : value;
    const address = (row, column) => letter(column) + (row + 1);

    function clear() {
        dialog.close();
        vertical.clear();
        horizontal.clear();
        selected = cursor = block = table = painted = null;
        reading = false;
        names = [];
        viewport.replaceChildren();
        edit.disabled = true;
        byId('address').textContent = '—';
        byId('value').textContent = '';
        byId('range').textContent = '';
    }

    function updateEditButton() {
        edit.disabled = !canEdit() || !selected || !!cursor;
    }

    function mark(button, active) {
        button.classList.toggle('selected', active);
        button.tabIndex = active ? 0 : -1;
        const cell = button.parentElement;
        cell.parentElement.cells[0].classList.toggle('active', active);
        table.tHead.rows[0].cells[cell.cellIndex].classList.toggle('active', active);
    }

    function buttonAt(row, column) {
        const line = table.tBodies[0].rows[row - painted.row];
        return line?.cells[column - painted.column + 1]?.firstElementChild;
    }

    function select(row, column) {
        const button = buttonAt(row, column);
        if (!button) return false;
        if (selected?.button) mark(selected.button, false);
        else table.tHead.querySelector('.active')?.classList.remove('active');
        const value = block.rows[row - block.row][column - block.column] ?? '';
        selected = { row, column, button, value };
        cursor = null;
        mark(button, true);
        byId('address').textContent = address(row, column);
        byId('value').textContent = excerpt(value);
        updateEditButton();
        button.focus({ preventScroll: true });
        return true;
    }

    function move(row, column) {
        if (row < 0 || column < 0 || row >= vertical.count || column >= horizontal.count) return;
        vertical.reveal(row);
        horizontal.reveal(column);
        if (!select(row, column)) {
            cursor = { row, column };
            edit.disabled = true;
            viewport.focus({ preventScroll: true });
        }
        refresh();
    }

    function begin(replacement) {
        if (!canEdit()) return;
        const { row, column, value } = selected;
        byId('cell-title').textContent = address(row, column) + (names[column] ? ' · ' + label(column) : '');
        field.value = value;
        // Textareas normalize CRLF. Applying an untouched value must be a no-op.
        initial = field.value;
        if (replacement !== undefined) field.value = replacement;
        dialog.showModal();
        field.focus();
        if (replacement === undefined) field.select();
        else field.setSelectionRange(field.value.length, field.value.length);
    }

    function change(value, advance = false) {
        if (!canEdit()) return;
        const { row, column, value: before } = selected;
        if (before !== value) commit({ row, column, before, after: value }, advance);
        else if (advance && row + 1 < vertical.count) move(row + 1, column);
        else move(row, column);
    }

    function showValue(button, row, column, value) {
        const edited = changed(row, column);
        button.classList.toggle('changed', edited);
        button.textContent = excerpt(value);
        button.setAttribute('aria-label', [format(row + 1), label(column),
            button.textContent || 'Empty', edited ? 'Edited' : ''].filter(Boolean).join(', '));
    }

    function heading(row, text, scope) {
        const cell = document.createElement('th');
        cell.scope = scope;
        cell.textContent = text;
        row.append(cell);
        return cell;
    }

    function header() {
        const head = table.createTHead();
        head.replaceChildren();
        const row = head.insertRow();
        heading(row, '#', 'col');
        row.setAttribute('aria-rowindex', 1);
        for (const item of horizontal.items) {
            const column = horizontal.base + item.index;
            const cell = heading(row, label(column), 'col');
            cell.setAttribute('aria-colindex', column + 2);
            if (names[column]) {
                const badge = document.createElement('small');
                badge.textContent = letter(column) + ' ';
                cell.prepend(badge);
            }
        }
    }

    function fillRow(row, position) {
        const values = block.rows[position - block.row];
        row.setAttribute('aria-rowindex', position + 2);
        heading(row, format(position + 1), 'row');
        for (const item of horizontal.items) {
            const column = horizontal.base + item.index;
            const index = column - block.column;
            const cell = row.insertCell();
            cell.setAttribute('aria-colindex', column + 2);
            if (!values || index < 0 || index >= block.width) {
                cell.className = 'waiting';
                continue;
            }
            const button = document.createElement('button');
            button.tabIndex = -1;
            showValue(button, position, column, values[index] ?? '');
            cell.onclick = () => move(position, column);
            cell.ondblclick = () => begin();
            cell.append(button);
        }
    }

    function render() {
        const columnsChanged = painted?.column !== horizontal.start || painted?.right !== horizontal.stop;
        const rebuild = columnsChanged || painted.block !== block;
        if (!rebuild && painted.row === vertical.start && painted.bottom === vertical.stop) return;
        const focused = viewport.contains(document.activeElement);
        if (columnsChanged) header();
        const body = table.tBodies[0] || table.createTBody();
        if (rebuild) body.replaceChildren();
        else {
            // Keep overlapping rows mounted so focus and double clicks
            // survive an ordinary wheel step.
            const remove = Math.min(body.rows.length, vertical.start - painted.row);
            for (let i = 0; i < remove; i++) body.deleteRow(0);
            const trim = Math.min(body.rows.length, painted.bottom - vertical.stop);
            for (let i = 0; i < trim; i++) body.deleteRow(-1);
        }
        for (const item of vertical.items) {
            const position = vertical.base + item.index;
            const index = position - vertical.start;
            if (body.rows[index]?.getAttribute('aria-rowindex') === String(position + 2)) continue;
            fillRow(body.insertRow(index), position);
        }
        painted = { block, row: vertical.start, bottom: vertical.stop,
            column: horizontal.start, right: horizontal.stop };
        if (selected) {
            selected.button = buttonAt(selected.row, selected.column);
            if (selected.button) mark(selected.button, true);
            if (focused) (selected.button || viewport).focus({ preventScroll: true });
        }
        if (cursor) select(cursor.row, cursor.column);
    }

    function covered(data) {
        return vertical.covered(data.row, data.rows.length)
            && horizontal.covered(data.column, data.width);
    }

    function refresh() {
        if (!table) return;
        if (Math.round(viewport.scrollTop) !== vertical.physical) viewport.scrollTop = vertical.physical;
        if (Math.round(viewport.scrollLeft) !== horizontal.physical) viewport.scrollLeft = horizontal.physical;
        render();
        table.tBodies[0].style.top = headerHeight + vertical.offset + 'px';
        table.style.setProperty('--start', horizontal.offset + 'px');
        const range = 'Rows ' + format(vertical.first + 1) + '–' + format(vertical.after);
        if (byId('range').textContent !== range) byId('range').textContent = range;

        // Allow one read in flight. After a fast fling, ask for the latest
        // viewport instead of making the worker visit every skipped row.
        if (reading || covered(block)) return;
        const rows = vertical.range(rowBuffer);
        const columns = horizontal.range(columnBuffer);
        reading = true;
        read({ row: rows.start, column: columns.start, count: rows.length, width: columns.length });
    }

    function resize(rows, columns) {
        if (!table) return;
        // A file can start with several windows of empty records. Keep
        // the first block until a later window establishes the width.
        if (!rows || !columns) {
            viewport.replaceChildren('No data rows. Check the header in File settings.');
            return;
        }
        if (!table.isConnected) viewport.replaceChildren(table);
        const width = viewport.clientWidth - gutter;
        const height = viewport.clientHeight - headerHeight;
        const columnSize = Math.max(164, Math.floor(width / columns));
        vertical.resize(rows, rowHeight, height);
        horizontal.resize(columns, columnSize, width);
        table.style.height = headerHeight + Math.min(rows * rowHeight, vertical.travel + height) + 'px';
        table.style.width = gutter + horizontal.travel + width + 'px';
        table.style.setProperty('--column', columnSize + 'px');
        table.setAttribute('aria-rowcount', rows + 1);
        table.setAttribute('aria-colcount', columns + 1);
        refresh();
        updateEditButton();
    }

    function open(file, headings, status, data) {
        names = headings;
        block = data;
        table = document.createElement('table');
        table.setAttribute('aria-label', file);
        table.style.setProperty('--gutter', gutter + 'px');
        table.style.setProperty('--header', headerHeight + 'px');
        table.style.setProperty('--row', rowHeight + 'px');
        vertical.position = horizontal.position = 0;
        cursor = { row: 0, column: 0 };
        resize(status.rows, status.columns);
    }

    function receive(data) {
        reading = false;
        if (!data) {
            cursor = null;
            updateEditButton();
            return;
        }
        if (covered(data)) block = data;
        refresh();
    }

    function update(row, column, value, advance) {
        // Undo can target an offscreen cell. A scroll may cancel the
        // pending selection before its row comes back from the worker.
        if (selected?.row === row && selected.column === column) {
            selected.value = value;
            byId('value').textContent = excerpt(value);
        }
        const button = buttonAt(row, column);
        if (block.rows[row - block.row] && column >= block.column && column < block.column + block.width) {
            block.rows[row - block.row][column - block.column] = value;
        }
        if (button) showValue(button, row, column, value);
        move(advance && row + 1 < vertical.count ? row + 1 : row, column);
    }

    viewport.onscroll = () => {
        if (!table?.isConnected) return;
        vertical.scroll(viewport.scrollTop);
        horizontal.scroll(viewport.scrollLeft);
        if (cursor && (cursor.row < vertical.first || cursor.row >= vertical.after
            || cursor.column < horizontal.first || cursor.column >= horizontal.after)) {
            cursor = null;
            updateEditButton();
        }
        refresh();
    };
    new ResizeObserver(() => resize(vertical.count, horizontal.count)).observe(viewport);
    viewport.onkeydown = event => {
        if (!selected || event.isComposing || event.altKey) return;
        const { row, column } = cursor || selected;
        const command = event.ctrlKey || event.metaKey;
        if (command && !['Home', 'End'].includes(event.key)) return;
        const steps = { ArrowLeft: [0, -1], ArrowRight: [0, 1], ArrowDown: [1, 0], ArrowUp: [-1, 0] };
        const step = steps[event.key];
        const stride = Math.max(1, Math.floor(vertical.available / rowHeight));
        if (step) move(row + step[0], column + step[1]);
        else if (event.key === 'Home') move(command ? 0 : row, 0);
        else if (event.key === 'End') move(command ? vertical.count - 1 : row, horizontal.count - 1);
        else if (event.key === 'PageDown' || event.key === 'PageUp') {
            const delta = event.key === 'PageDown' ? stride : -stride;
            vertical.seek(vertical.position + delta * rowHeight);
            move(Math.max(0, Math.min(vertical.count - 1, row + delta)), column);
        } else if (cursor) return;
        else if (event.key === 'Enter' || event.key === 'F2') begin();
        else if (event.key === 'Delete' || event.key === 'Backspace') change('');
        else if (event.key.length === 1) begin(event.key);
        else return;
        event.preventDefault();
    };
    viewport.oncopy = event => {
        if (!selected || cursor) return;
        event.preventDefault();
        event.clipboardData.setData('text/plain', selected.value);
    };
    viewport.onpaste = event => {
        if (!selected || cursor) return;
        event.preventDefault();
        change(event.clipboardData.getData('text/plain'));
    };
    edit.onclick = () => begin();
    byId('cancel-edit').onclick = () => dialog.close();
    function apply(advance) {
        dialog.close();
        change(field.value === initial ? selected.value : field.value, advance);
    }
    field.onkeydown = event => {
        if (event.key === 'Enter' && !event.shiftKey && !event.isComposing) {
            event.preventDefault();
            apply(true);
        }
    };
    byId('edit-value').onsubmit = event => {
        event.preventDefault();
        apply(false);
    };

    return { open, resize, receive, update, clear, jump: row => move(row, selected?.column ?? 0) };
}
