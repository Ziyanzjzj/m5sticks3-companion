// sw.js — app shell cache. Network-first for our files (updates show up on next load),
// cache-first for the pinned (immutable) mqtt.js CDN build. Bump CACHE when the shell list changes.
const CACHE = 'companion-shell-v11';
const MQTT_CDN = 'https://unpkg.com/mqtt@5.15.2/dist/mqtt.min.js';
const ANIMS = [
  'idle', 'walk', 'happy', 'sad', 'sleep', 'angry', 'eat', 'wag', 'sit', 'headphone', 'coding', 'pet',
  'work', 'game', 'shower', 'movie', 'workout', 'drink', 'hug',
];
const SHELL = [
  './', './index.html', './app.js', './mqtt-client.js', './audio-engine.js', './protocol.js', './db.js',
  './style.css', './manifest.webmanifest', './icons/icon-192.png', './icons/icon-512.png',
  './avatar/avatar.css', ...ANIMS.map((a) => `./avatar/${a}.png`),
];

self.addEventListener('install', (e) => {
  e.waitUntil(caches.open(CACHE)
    .then((c) => Promise.allSettled([c.addAll(SHELL), c.add(new Request(MQTT_CDN, { mode: 'cors' }))]))
    .then(() => self.skipWaiting()));
});

self.addEventListener('activate', (e) => {
  e.waitUntil(caches.keys()
    .then((keys) => Promise.all(keys.filter((k) => k !== CACHE).map((k) => caches.delete(k))))
    .then(() => self.clients.claim()));
});

self.addEventListener('fetch', (e) => {
  const req = e.request;
  if (req.method !== 'GET') return;
  if (req.url === MQTT_CDN) {
    e.respondWith(caches.match(req).then((hit) => hit || fetch(req)));
    return;
  }
  const url = new URL(req.url);
  if (url.origin !== self.location.origin) return;
  // navigations like index.html?act=eat share one cache entry (no query in the key)
  const key = req.mode === 'navigate' ? new Request(url.origin + url.pathname) : req;
  // revalidate with the server (bypass HTTP cache); a navigate-mode Request can't take an init, so refetch by URL
  const net = req.mode === 'navigate' ? fetch(url.href, { cache: 'no-cache', credentials: 'same-origin' }) : fetch(req, { cache: 'no-cache' });
  e.respondWith(net.then((res) => {
    if (res.ok) { const copy = res.clone(); caches.open(CACHE).then((c) => c.put(key, copy)); }
    return res;
  }).catch(async () =>
    (await caches.match(key, { ignoreSearch: true })) ||
    (req.mode === 'navigate' && (await caches.match('./index.html'))) ||
    new Response('离线且没有缓存', { status: 503, headers: { 'content-type': 'text/plain; charset=utf-8' } })));
});

// Native Web Push (iOS 16.4+ Home Screen PWA & Android Chrome)
self.addEventListener('push', (e) => {
  let data = {};
  try { data = e.data ? e.data.json() : {}; } catch { data = { body: e.data ? e.data.text() : '' }; }
  const title = data.title || '🐾 小分身';
  const body = data.body || '你有一条新消息～';
  e.waitUntil(self.registration.showNotification(title, {
    body,
    icon: './icons/icon-192.png',
    badge: './icons/icon-192.png',
    tag: data.tag || 'companion-msg',
    renotify: true,
    data: { url: data.url || './' },
  }));
});

self.addEventListener('notificationclick', (e) => {
  e.notification.close();
  const scopeUrl = new URL('./', self.registration.scope).href;
  e.waitUntil((async () => {
    const list = await self.clients.matchAll({ type: 'window', includeUncontrolled: true });
    for (const c of list) {
      if (c.url.startsWith(scopeUrl) && 'focus' in c) {
        c.postMessage({ type: 'push-open' });
        return c.focus();
      }
    }
    return self.clients.openWindow(scopeUrl);
  })());
});
