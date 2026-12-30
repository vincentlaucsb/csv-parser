import { test } from 'node:test';
import assert from 'node:assert/strict';
import { needsBuild, releaseTag, shouldPublish } from '../scripts/release.mjs';

const old = { name: 'quail-csv', version: '0.1.0' };
const next = { ...old, version: '0.1.1' };
const registry = { name: old.name, versions: { '0.1.0': old }, 'dist-tags': { latest: old.version } };
const offline = async () => { throw Error('network failure'); };

test('build the first tarball and each updated version with a matching lockfile', () => {
    const lock = { ...next, packages: { '': next } };
    assert.equal(needsBuild(null, next, lock), true);
    assert.equal(needsBuild(old, next, lock), true);
    assert.equal(needsBuild(next, { ...next, description: 'changed' }, lock), false);
    assert.throws(() => needsBuild(old, next, { ...lock, packages: { '': old } }), /lock/);
    assert.throws(() => needsBuild(old, next, { ...lock, ...old }), /lock/);
    assert.throws(() => needsBuild(old, { ...next, name: 'other' }, lock), /name/);
});

test('initial setup, unchanged version and invalid transitions never query npm', async () => {
    assert.equal(await shouldPublish(null, old, offline), false);
    assert.equal(await shouldPublish(old, { ...old, description: 'new' }, offline), false);
    for (const version of ['0.0.1', 'v0.1.1', '0.1.1+build', '1.02.3', 'next'])
        await assert.rejects(shouldPublish(old, { ...old, version }, offline), /version/);
    await assert.rejects(shouldPublish(old, { ...next, name: 'other' }, offline), /rename/);
});

test('the first stable release advances latest from 0.1.1', async () => {
    const stable = { ...old, version: '1.0.0' };
    const versions = { ...registry.versions, [next.version]: next };
    const published = { ...registry, versions, 'dist-tags': { latest: next.version } };
    assert.equal(releaseTag(stable.version), 'latest');
    assert.equal(await shouldPublish(next, stable, async () => Response.json(published)), true);
    versions[stable.version] = stable;
    assert.equal(await shouldPublish(next, stable, async () => Response.json(published)), false);
});

test('prereleases advance next without replacing latest', async () => {
    const beta = { ...old, version: '0.2.0-beta.2' };
    assert.equal(releaseTag(beta.version), 'next');
    assert.equal(releaseTag(next.version), 'latest');
    assert.equal(await shouldPublish(old, beta, async () => Response.json(registry)), true);
    const staged = async () => Response.json({ ...registry,
        versions: { ...registry.versions, [beta.version]: beta },
        'dist-tags': { latest: old.version, next: beta.version } });
    await assert.rejects(shouldPublish(old, { ...old, version: '0.2.0-beta.1' }, staged), /next backwards/);
    assert.equal(await shouldPublish(beta, { ...old, version: '0.2.0-beta.10' }, staged), true);
    assert.equal(await shouldPublish(beta, { ...old, version: '0.2.0' }, staged), true);
});

test('only a forward unpublished version of an existing package qualifies', async () => {
    assert.equal(await shouldPublish(old, next, async url => {
        assert.equal(url, 'https://registry.npmjs.org/quail-csv');
        return Response.json(registry);
    }), true);
    const versions = { ...registry.versions, [next.version]: next };
    assert.equal(await shouldPublish(old, next, async () => Response.json({ ...registry, versions })), false);
    await assert.rejects(shouldPublish({ ...old, version: '0.0.1' }, { ...old, version: '0.0.2' },
        async () => Response.json(registry)), /backwards/);
});

test('a scoped registry name is URL-encoded', async () => {
    const name = '@example/csv';
    assert.equal(await shouldPublish({ ...old, name }, { ...next, name }, async url => {
        assert.equal(url, 'https://registry.npmjs.org/@example%2fcsv');
        return Response.json({ ...registry, name });
    }), true);
});

test('registry, authentication and metadata failures fail closed', async () => {
    for (const status of [401, 403, 404, 429, 500])
        await assert.rejects(shouldPublish(old, next, async () => new Response(null, { status })), /registry/);
    for (const data of [null, {}, { ...registry, name: 'other' }, { ...registry, versions: {} }])
        await assert.rejects(shouldPublish(old, next, async () => Response.json(data)), /metadata/);
    await assert.rejects(shouldPublish(old, next, offline), /network/);
    await assert.rejects(shouldPublish(old, next, async () => new Response('<html>')), SyntaxError);
});
