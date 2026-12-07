/* Chytrá budka manager — service worker (#118).
 *
 * It caches the app shell only: the page "/" (network first, the cached copy
 * only when offline) and the hashed /assets/* bundles (immutable, cache
 * first). Everything else goes straight to the network and is never stored:
 * the API, the websocket, live video and audio, photos, the login flow, icons.
 * A deploy can't leave a stale UI: "/" always comes from the network when it
 * is reachable, and the page itself offers a reload when a newer build
 * appears (pwa.ts). Old bundles are pruned when a new "/" is cached. */
const CACHE = "budka-shell-v1";

self.addEventListener("install", (e) => {
  e.waitUntil(caches.open(CACHE).then((c) => c.add("/")).catch(() => undefined));
  self.skipWaiting();
});

self.addEventListener("activate", (e) => {
  e.waitUntil(
    caches.keys()
      .then((ks) => Promise.all(ks.filter((k) => k !== CACHE).map((k) => caches.delete(k))))
      .then(() => self.clients.claim()),
  );
});

self.addEventListener("fetch", (e) => {
  const r = e.request;
  if (r.method !== "GET") return;
  const u = new URL(r.url);
  if (u.origin !== self.location.origin) return;
  if (r.mode === "navigate" && u.pathname === "/") e.respondWith(shell(r));
  else if (u.pathname.startsWith("/assets/")) e.respondWith(asset(r));
  /* anything else: not handled, the browser fetches it as usual */
});

async function shell(r) {
  try {
    const res = await fetch(r);
    if (res.ok && res.type === "basic") {
      const c = await caches.open(CACHE);
      await c.put("/", res.clone());
      prune(c, await res.clone().text());
    }
    return res;
  } catch {
    return (await caches.match("/")) || Response.error();
  }
}

async function asset(r) {
  const hit = await caches.match(r);
  if (hit) return hit;
  const res = await fetch(r);
  if (res.ok && res.type === "basic") (await caches.open(CACHE)).put(r, res.clone());
  return res;
}

/* drop cached bundles the current "/" no longer names */
async function prune(c, html) {
  const keep = new Set(html.match(/\/assets\/[^"' )]+/g) || []);
  for (const k of await c.keys()) {
    const p = new URL(k.url).pathname;
    if (p.startsWith("/assets/") && !keep.has(p)) c.delete(k);
  }
}
