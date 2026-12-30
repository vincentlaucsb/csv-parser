// The packager fills these in from the files shipped with this build.
const files = new Set(/* assets */);
const prefix = 'quail-csv:' + self.registration.scope + ':';
const version = prefix + '__VERSION__';

self.addEventListener('install', event => {
    event.waitUntil((async () => {
        const cache = await caches.open(version);
        await cache.addAll([...files].map(file => new Request(file, { cache: 'reload' })));
    })());
});

// Let open sheets keep their original worker and writer until they close.
self.addEventListener('activate', event => {
    event.waitUntil((async () => {
        for (const key of await caches.keys()) {
            if (key.startsWith(prefix) && key !== version) await caches.delete(key);
        }
        await self.clients.claim();
    })());
});

self.addEventListener('fetch', event => {
    const { request } = event;
    const scope = self.registration.scope;
    if (request.method !== 'GET' || !request.url.startsWith(scope)) return;
    const name = request.url.slice(scope.length).split('?')[0] || 'index.html';
    if (!files.has(name)) return;
    event.respondWith((async () => {
        const cache = await caches.open(version);
        return await cache.match(name) || fetch(request);
    })());
});
