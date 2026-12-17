// All contenders receive the same disk-backed File selected by Playwright.
// The file read, UTF-8 conversion and full row materialization are timed together.
export async function compareFile(file, name, csv, verify) {
    if (!(file instanceof File)) throw Error('Expected a selected local file');
    const samples = {};
    let rows;
    const orders = [
        ['wasm', 'papaFile', 'papaText'], ['papaText', 'papaFile', 'wasm'],
        ['papaFile', 'papaText', 'wasm'], ['wasm', 'papaText', 'papaFile'],
        ['papaText', 'wasm', 'papaFile'], ['papaFile', 'wasm', 'papaText'],
    ];
    for (const dynamicTyping of [false, true]) {
        const config = { delimiter: ',', newline: '\r\n', dynamicTyping };
        const methods = {
            wasm: async () => csv.parse(await file.arrayBuffer(), { dynamicTyping: dynamicTyping ? 'papaparse' : false }),
            papaFile: () => new Promise((resolve, reject) => {
                Papa.parse(file, { ...config, complete: resolve, error: reject });
            }),
            papaText: async () => Papa.parse(await file.text(), { ...config }),
        };
        const times = samples[dynamicTyping ? 'typed' : 'parse'] = { wasm: [], papaFile: [], papaText: [] };
        for (let round = -2; round < orders.length; ++round) {
            const results = {};
            for (const key of orders[round < 0 ? round + 2 : round]) {
                const start = performance.now();
                results[key] = await methods[key]();
                const ms = performance.now() - start;
                if (round >= 0) times[key].push(ms);
            }
            rows = results.wasm.length;
            for (const { data, errors } of [results.papaFile, results.papaText]) {
                if (errors.length) throw Error(JSON.stringify(errors[0]));
                // The fixtures have a final CRLF. Papa emits one extra empty
                // record for it. Preserve any actual blank lines in the file.
                const last = data.at(-1);
                if (data.length === rows + 1 && last.length === 1 && last[0] === (dynamicTyping ? null : ''))
                    data.pop();
                await verify(results.wasm, data);
            }
        }
    }
    return { name, filename: file.name, bytes: file.size, rows, samples };
}
