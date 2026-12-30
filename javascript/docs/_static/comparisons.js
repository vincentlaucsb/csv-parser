const panels = document.querySelectorAll('.comparison');
const labels = { numeric: 'Numeric', mixed: 'Mixed', timestamps: 'Timestamps', text: 'Text' };

function median(samples) {
    const sorted = [...samples].sort((a, b) => a - b);
    const middle = sorted.length >> 1;
    return (sorted[middle] + sorted[sorted.length - 1 - middle]) / 2;
}

async function measurements(name) {
    const response = await fetch(new URL('./' + name + '.json', import.meta.url));
    if (!response.ok) throw Error('Could not load ' + name);
    return response.json();
}

async function showFileRace(panel) {
    const report = await measurements('typing');
    const runtime = panel.querySelector('[name=runtime]');
    const file = panel.querySelector('[name=file]');
    for (const { name, bytes } of report.results)
        file.add(new Option(labels[name] + ' · ' + (bytes / 1e6).toFixed(1) + ' MB', name));
    file.value = 'mixed';

    const rows = [...panel.querySelectorAll('[data-series]')];
    function draw() {
        const dataset = report.results.find(result => result.name === file.value);
        const times = rows.map(row => median(dataset[runtime.value][row.dataset.series]));
        const longest = Math.max(...times);
        rows.forEach((row, index) => {
            row.querySelector('b').textContent = times[index].toFixed(1) + ' ms';
            row.style.setProperty('--width', 100 * times[index] / longest + '%');
        });
    }
    panel.addEventListener('change', draw);
    draw();
    panel.hidden = false;
}

function populate(panel, report) {
    const runtime = panel.dataset.runtime;
    const quailText = 'Quail CSV · strings only';
    const papaText = 'Papa Parse · strings only';
    const quailTyped = 'Quail CSV type inference';
    const quailPapa = 'Quail CSV with Papa Parse rules';
    const papaTyped = 'Papa Parse type inference';
    const series = panel.hasAttribute('data-memory') ? [
        ['off', quailText, '#f3b36e'],
        ['papaText', papaText, '#a3aed0'],
        ['native', quailTyped, '#cf581d'],
        ['papaparse', quailPapa, '#14796f'],
        ['papaTyped', papaTyped, '#55658f'],
    ] : panel.hasAttribute('data-typed') ? [
        ['native1', quailTyped + ' · 1 thread', '#f3b36e'],
        ['native4', quailTyped + ' · 4 workers', '#cf581d'],
        ['papaparse1', quailPapa + ' · 1 thread', '#73c7b9'],
        ['papaparse4', quailPapa + ' · 4 workers', '#14796f'],
        ['papaTyped', papaTyped + ' · 1 thread', '#7986ab'],
    ] : [
        ['off1', quailText + ' · 1 thread', '#f3b36e'],
        ['off4', quailText + ' · 4 workers', '#cf581d'],
        ['papaText', papaText + ' · 1 thread', '#7986ab'],
    ];
    const data = report.results.map(file => ({
        label: labels[file.name],
        segments: series.map(([key, label, color]) => ({
            label, color, value: median(file[runtime][key]),
        })),
    }));

    const table = document.createElement('table');
    const heading = table.createTHead().insertRow();
    for (const name of ['Time (ms)', ...data.map(d => d.label)]) {
        const th = document.createElement('th');
        th.scope = 'col';
        th.textContent = name;
        heading.append(th);
    }
    const body = table.createTBody();
    series.forEach(([, label, color], index) => {
        const row = body.insertRow();
        const th = document.createElement('th');
        th.scope = 'row';
        th.textContent = label;
        th.style.setProperty('--series', color);
        row.append(th);
        for (const { segments } of data) row.insertCell().textContent = segments[index].value.toFixed(1);
    });
    const plot = document.createElement('div');
    plot.setAttribute('aria-hidden', 'true');
    panel.append(plot, table);
    return { data, plot };
}

function alignLegend(svg) {
    // svgplot wraps the legend but reserves the width of one long line.
    // Use the plot width and align the keys in columns across those lines.
    const width = svg.querySelector('svg').width.baseVal.value;
    const box = svg.viewBox.baseVal;
    box.width = width - 2 * box.x;
    for (const selector of ['.legend-marker', '.legend-label']) {
        const items = [...svg.querySelectorAll(selector)];
        const rows = [...new Set(items.map(item => item.getAttribute('y')))];
        const columns = Math.ceil(items.length / rows.length);
        const left = Number(items[0].getAttribute('x'));
        items.forEach((item, index) => {
            item.setAttribute('x', (left + index % columns * width / columns).toFixed(1));
            item.setAttribute('y', rows[Math.floor(index / columns)]);
        });
    }
}

async function showGallery() {
    const charts = [];
    const environment = new Map();
    for (const [memory, name] of [[true, 'strings'], [false, 'typing']]) {
        const targets = Array.from(panels).filter(panel => panel.hasAttribute('data-memory') === memory);
        try {
            const report = await measurements(name);
            const details = `${report.rounds} measured runs after ${report.warmups} warmups. ` +
                `Node.js ${report.node} · Chromium ${report.chromium} · Papa Parse ${report.papa} · ${report.cpu} · ${report.os}`;
            environment.set(details, memory ? 'In-memory strings' : 'Files');
            for (const panel of targets) charts.push(populate(panel, report));
        } catch {
            for (const panel of targets) panel.textContent = 'Could not load measurements. Try the data link above.';
        }
    }
    for (const [details, label] of environment) {
        const line = document.createElement('span');
        line.textContent = environment.size > 1 ? label + ' — ' + details : details;
        document.querySelector('#environment').append(line, document.createElement('br'));
    }
    const compact = matchMedia('(max-width: 38rem)');
    let revision = 0;
    async function render() {
        const current = ++revision;
        try {
            const { barChart } = await import('./svgplot/charts.js');
            for (const { data, plot } of charts) {
                const svg = await barChart(document.createElement('div'), {
                    mode: 'grouped', width: compact.matches ? 428 : 680, height: 330, data,
                    yLabel: 'Time (ms)', legend: compact.matches ? false : { position: 'bottom' },
                });
                if (revision !== current) return;
                if (!compact.matches) alignLegend(svg);
                plot.replaceChildren(svg);
            }
        } catch (error) {
            // The tables remain available if WASM is disabled.
            console.warn('Could not draw comparison', error);
        }
    }
    compact.addEventListener('change', render);
    await render();
}

const race = document.querySelector('#file-race');
if (race) {
    showFileRace(race).catch(() => {
        race.textContent = 'Could not load measurements. Try the benchmark gallery below.';
        race.hidden = false;
    });
} else {
    showGallery();
}
