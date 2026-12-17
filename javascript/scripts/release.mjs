import { execFileSync } from 'node:child_process';
import { appendFileSync, readFileSync } from 'node:fs';
import { pathToFileURL } from 'node:url';

// Runs before npm ci, including the first push that adds the package.
export function needsBuild(previous, current, lock) {
    if (current.name !== 'quail-csv') throw new Error('Unexpected npm package name');
    if (!current.version || [lock, lock.packages?.['']].some(entry =>
        entry?.name !== current.name || entry.version !== current.version))
        throw new Error('Update package-lock.json together with package.json');
    return !previous || previous.version !== current.version;
}

export function releaseTag(version) {
    return version.includes('-') ? 'next' : 'latest';
}

export async function shouldPublish(previous, current, request = fetch) {
    if (!previous) return false; // First publication is manual.
    if (current.name !== previous.name) throw new Error('Package rename requires manual setup');
    if (current.version === previous.version) return false;
    const { default: semver } = await import('semver');
    if (!current.version || semver.valid(current.version) !== current.version ||
        !semver.gt(current.version, previous.version)) throw new Error('Expected a version increase in canonical SemVer');

    // Query the existing public package. A 404 can also mask an auth or routing
    // error. Only a valid packument can establish absence of a specific version.
    const url = 'https://registry.npmjs.org/' + current.name.replace('/', '%2f');
    const response = await request(url, { redirect: 'error', signal: AbortSignal.timeout(15000) });
    if (response.status === 404) throw new Error('Missing npm registry package. See DEVELOPMENT.md for first publication.');
    if (!response.ok) throw new Error('npm registry returned ' + response.status);
    const data = await response.json();
    const latest = data?.['dist-tags']?.latest;
    if (data?.name !== current.name || typeof latest !== 'string' ||
        data.versions?.[latest]?.version !== latest) throw new Error('Invalid npm registry metadata');
    if (Object.hasOwn(data.versions, current.version)) return false;
    if (!semver.gt(current.version, latest)) throw new Error('Refusing to move latest backwards');
    const next = data['dist-tags'].next;
    if (releaseTag(current.version) === 'next' && next !== undefined &&
        (data.versions[next]?.version !== next || !semver.gt(current.version, next)))
        throw new Error('Refusing to move next backwards');
    return true;
}

if (import.meta.url === pathToFileURL(process.argv[1]).href) {
    const before = process.env.BEFORE;
    if (!/^[a-f0-9]{40}$/.test(before)) throw new Error('Missing push base SHA');
    const git = (...args) => execFileSync('git', args, { encoding: 'utf8' });
    const path = 'javascript/package.json';
    const previous = !/^0{40}$/.test(before) && git('ls-tree', '--full-tree', before, '--', path)
        ? JSON.parse(git('show', before + ':' + path)) : null;
    const current = JSON.parse(readFileSync('package.json'));
    const build = needsBuild(previous, current, JSON.parse(readFileSync('package-lock.json')));
    console.log(previous?.version ?? 'initial', '->', current.version);
    if (process.argv.includes('--detect')) {
        appendFileSync(process.env.GITHUB_OUTPUT, 'build=' + build + '\n');
    } else {
        const publish = await shouldPublish(previous, current);
        const tag = releaseTag(current.version);
        console.log(publish ? 'Eligible for ' + tag : 'Skipping publication');
        appendFileSync(process.env.GITHUB_OUTPUT, 'publish=' + publish + '\ntag=' + tag + '\n');
    }
}
