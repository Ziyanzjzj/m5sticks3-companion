// sw.js — app shell cache. Cache-first for sprites/icons/CDN (0 ms loads on mobile),
// stale-while-revalidate for HTML/JS/CSS (instant open + silent background update).
const CACHE = 'companion-shell-v14';
const MQTT_CDN = 'https://unpkg.com/mqtt@5.15.2/dist/mqtt.min.js';
const ANIMS = [
  'idle', 'walk', 'happy', 'sad', 'sleep', 'angry', 'eat', 'wag', 'sit', 'headphone', 'coding', 'pet',
  'work', 'game', 'shower', 'movie', 'workout', 'drink', 'hug',
];
const SHELL = [
  './', './index.html', './app.js', './mqtt-client.js', './audio-engine.js', './protocol.js', './db.js',
  './style.css', './manifest.webmanifest', './icons/icon-192.png', './icons/icon-512.png',
  './avatar/avatar.css', ...ANIMS.map((a) => `./avatar/${a}.webp`),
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
  // Static media (avatars & icons): cache-first for instant 0 ms rendering; versioned by CACHE bump.
  if (url.pathname.includes('/avatar/') || url.pathname.includes('/icons/')) {
    e.respondWith(caches.match(req).then((hit) => hit || fetch(req).then((res) => {
      if (res.ok) { const copy = res.clone(); caches.open(CACHE).then((c) => c.put(req, copy)); }
      return res;
    })));
    return;
  }
  // App shell (HTML/JS/CSS): stale-while-revalidate (instant open from cache, silent refresh in background).
  const key = req.mode === 'navigate' ? new Request(url.origin + url.pathname) : req;
  const fetchFresh = () => (req.mode === 'navigate'
    ? fetch(url.href, { cache: 'no-cache', credentials: 'same-origin' })
    : fetch(req, { cache: 'no-cache' })
  ).then((res) => {
    if (res.ok) { const copy = res.clone(); caches.open(CACHE).then((c) => c.put(key, copy)); }
    return res;
  });
  e.respondWith(caches.match(key, { ignoreSearch: true }).then((hit) => {
    const net = fetchFresh().catch(() => null);
    if (hit) { e.waitUntil(net); return hit; }
    return net.then((r) => r ||
      (req.mode === 'navigate' && caches.match('./index.html')) ||
      new Response('离线且没有缓存', { status: 503, headers: { 'content-type': 'text/plain; charset=utf-8' } }));
  }));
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
