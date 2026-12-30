// Keep the same seed reproducible in Node and the browser.
export function seededRows(seed, count, { width = 4, delimiter = ',', quoteChar = '"' } = {}) {
    function random() {
        seed = (Math.imul(seed, 1664525) + 1013904223) >>> 0;
        return seed / 2 ** 32;
    }
    const pick = items => items[Math.floor(random() * items.length)];
    const values = [
        '', ' ', '007', '-0', '1.25e-4', '9007199254740993', '0xFF', 'TRUE', 'false',
        '2024-02-29', '2025-12-01T00:00:00Z', 'é', 'e\u0301', '東京', '🦔', '\ufeff', '\0',
    ];
    const fragments = [
        delimiter, quoteChar, quoteChar.repeat(2), quoteChar + delimiter, '\r', '\n', '\r\n',
        '\t', ',', '"', '🦔', '\0', ' ', '',
    ];
    return Array.from({ length: count }, (_, i) => Array.from({ length: width }, (_, j) => {
        const value = pick(values);
        return random() < 0.5 ? value : pick(fragments) + i + '-' + j + value + pick(fragments);
    }));
}
