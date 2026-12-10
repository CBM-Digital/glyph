const scope = self.registration.scope;
const prefix = CACHE_NAMESPACE + ":" + scope + ":";
const version = RELEASE_VERSION;
const cacheName = prefix + version;
const files = RELEASE_FILES;

self.addEventListener("install", event => {
  event.waitUntil((async () => {
    // Reject a partial deployment before replacing the active release.
    if (new URL(self.location.href).searchParams.get("v") !== version)
      throw new Error("Offline release version mismatch");
    const existed = await caches.has(cacheName);
    const cache = await caches.open(cacheName);
    try {
      const requests = files.map(([path, integrity]) =>
        new Request(new URL(path, scope), {cache: "reload", integrity}));
      await cache.addAll(requests);
      await self.skipWaiting();
    } catch (error) {
      if (!existed) await caches.delete(cacheName);
      throw error;
    }
  })());
});

self.addEventListener("activate", event => {
  event.waitUntil((async () => {
    for (const key of await caches.keys()) {
      if (key.startsWith(prefix) && key !== cacheName) await caches.delete(key);
    }
    await self.clients.claim();
  })());
});

self.addEventListener("fetch", event => {
  const request = event.request;
  if (request.method !== "GET" || !request.url.startsWith(scope)) return;
  event.respondWith((async () => {
    const cache = await caches.open(cacheName);
    const url = new URL(request.url);
    if (url.pathname === new URL("offline-version.json", scope).pathname) {
      try { return await fetch(request); } catch { /* use the installed version offline */ }
    }
    const rootPage = request.mode === "navigate" &&
      (url.pathname === new URL(scope).pathname || url.pathname === new URL("index.html", scope).pathname);
    return await cache.match(rootPage ? new URL("index.html", scope).href : request) || fetch(request);
  })());
});
