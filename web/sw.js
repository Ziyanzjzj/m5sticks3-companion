// sw.js — app shell cache. Network-first for our files (updates show up on next load),
// cache-first for the pinned (immutable) mqtt.js CDN build. Bump CACHE when the shell list changes.
const CACHE = 'companion-shell-v2';
const MQTT_CDN = 'https://unpkg.com/mqtt@5.15.2/dist/mqtt.min.js';
const ANIMS = ['idle', 'walk', 'happy', 'sad', 'sleep', 'angry', 'eat', 'wag', 'sit', 'headphone', 'coding', 'pet'];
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
  if (new URL(req.url).origin !== self.location.origin) return;
  e.respondWith(fetch(req).then((res) => {
    if (res.ok) { const copy = res.clone(); caches.open(CACHE).then((c) => c.put(req, copy)); }
    return res;
  }).catch(() => caches.match(req, { ignoreSearch: true })));
});
