// run.mjs — end-to-end test: aedes broker (TCP + WS) + static server for web/ + mock device + headless Chrome.
// Usage: npm test   (env: CHROME=/path/to/chrome, HEADFUL=1, KEEP=1 keeps servers up at the end)
import http from 'node:http';
import net from 'node:net';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { Aedes } from 'aedes';
import { WebSocketServer, createWebSocketStream } from 'ws';
import mqtt from 'mqtt';
import puppeteer from 'puppeteer-core';
import { MockDevice } from './mock-device.mjs';

const HERE = path.dirname(fileURLToPath(import.meta.url));
const WEB = path.resolve(HERE, '../../web');
const SHOTS = path.join(HERE, 'out/screenshots'); // run output (gitignored); curated copies live in screenshots/
const CHROME = process.env.CHROME || '/usr/bin/google-chrome';
const PET = 'e2e01';
const MQTT_CDN = 'https://unpkg.com/mqtt@5.15.2/dist/mqtt.min.js';
const MQTT_LOCAL = path.join(HERE, 'node_modules/mqtt/dist/mqtt.min.js');
setTimeout(() => { console.log('WATCHDOG: suite exceeded 10 min'); process.exit(2); }, 600000).unref();
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const nowSec = () => Math.floor(Date.now() / 1000);

// ---------------- infrastructure ----------------
const freePort = () => new Promise((r) => { const s = net.createServer().listen(0, () => { const p = s.address().port; s.close(() => r(p)); }); });

async function startBroker() {
  const aedes = await Aedes.createBroker();
  const tcpPort = await freePort(), wsPort = await freePort();
  const sockets = new Set();
  let tcp, web;
  const up = async () => {
    tcp = net.createServer(aedes.handle);
    web = http.createServer();
    new WebSocketServer({ server: web }).on('connection', (ws, req) => aedes.handle(createWebSocketStream(ws), req));
    for (const s of [tcp, web]) s.on('connection', (c) => { sockets.add(c); c.on('close', () => sockets.delete(c)); });
    await Promise.all([new Promise((r) => tcp.listen(tcpPort, r)), new Promise((r) => web.listen(wsPort, r))]);
  };
  // Outage: listeners closed + every connection dropped. Sessions/retained stay in aedes memory (like HiveMQ).
  const down = async () => {
    const closed = Promise.all([new Promise((r) => tcp.close(r)), new Promise((r) => web.close(r))]);
    for (const c of sockets) c.destroy();
    await closed;
  };
  await up();
  return { aedes, tcpPort, wsPort, up, down };
}

function startStatic() {
  const types = { '.html': 'text/html; charset=utf-8', '.js': 'text/javascript; charset=utf-8', '.css': 'text/css; charset=utf-8',
    '.png': 'image/png', '.svg': 'image/svg+xml', '.webmanifest': 'application/manifest+json', '.json': 'application/json' };
  const srv = http.createServer((req, res) => {
    let p = decodeURIComponent(new URL(req.url, 'http://x').pathname);
    if (p.endsWith('/')) p += 'index.html';
    const f = path.join(WEB, p);
    if (!f.startsWith(WEB) || !fs.existsSync(f)) { res.writeHead(404); res.end(); return; }
    res.writeHead(200, { 'content-type': types[path.extname(f)] || 'application/octet-stream', 'cache-control': 'no-store' });
    fs.createReadStream(f).pipe(res);
  });
  const sockets = new Set();
  srv.on('connection', (c) => { sockets.add(c); c.on('close', () => sockets.delete(c)); });
  return new Promise((r) => srv.listen(0, () => {
    const port = srv.address().port;
    r({
      srv, port,
      down: () => { const p = new Promise((ok) => srv.close(ok)); sockets.forEach((c) => c.destroy()); return p; },
      up: () => new Promise((ok) => srv.listen(port, ok)),
    });
  }));
}

async function waitFor(fn, ms = 8000, what = 'condition') {
  const t0 = Date.now();
  for (;;) {
    const v = await fn();
    if (v) return v;
    if (Date.now() - t0 > ms) throw new Error(`timeout waiting for ${what}`);
    await sleep(100);
  }
}

// fresh subscriber → what's retained on a topic right now
function getRetained(url, topic) {
  return new Promise((resolve, reject) => {
    const c = mqtt.connect(url, { clientId: 'probe-' + Math.random().toString(16).slice(2) });
    const t = setTimeout(() => { c.end(true); reject(new Error('no retained message on ' + topic)); }, 3000);
    c.on('connect', () => c.subscribe(topic));
    c.on('message', (_t, payload, packet) => { clearTimeout(t); c.end(true); resolve({ json: JSON.parse(payload.toString()), retain: packet.retain }); });
  });
}

// ---------------- test bookkeeping ----------------
const results = [];
async function check(name, fn) {
  const t0 = Date.now();
  try {
    const detail = await fn();
    results.push({ name, ok: true, detail: detail || '', ms: Date.now() - t0 });
    console.log(`  ✔ ${name}${detail ? '  — ' + detail : ''}`);
  } catch (e) {
    results.push({ name, ok: false, detail: e.message, ms: Date.now() - t0 });
    console.log(`  ✘ ${name}  — ${e.message}`);
    if (process.env.DEBUG) console.log('    console tail:\n    ' + consoleAll.slice(-10).join('\n    '));
  }
}
function assert(c, msg) { if (!c) throw new Error(msg); }
const near = (a, b, tol) => Math.abs(a - b) <= tol;

// ---------------- main ----------------
const broker = await startBroker();
const web = await startStatic();
const BASE = `http://localhost:${web.port}/`;
const TCP_URL = `mqtt://localhost:${broker.tcpPort}`;
const WS_URL = `ws://localhost:${broker.wsPort}`;
console.log(`broker tcp:${broker.tcpPort} ws:${broker.wsPort}  web:${BASE}`);

const dev = new MockDevice({ url: TCP_URL, petId: PET });
await dev.start();

// seed the device log with history so backfill must page (> 20 events), spread over the past week
const DAY = 86400;
const seedTs = (dAgo, h, m) => { const d = new Date(); d.setDate(d.getDate() - dAgo); d.setHours(h, m, 0, 0); return Math.floor(d / 1000); };
dev.event('boot', { fw: '2.0.0-mock' }, seedTs(6, 8, 0));
for (let d = 6; d >= 1; d--) {
  dev.event('pat', {}, seedTs(d, 21, 0)); dev.event('pat', {}, seedTs(d, 21, 1)); dev.event('pat', {}, seedTs(d, 21, 3));
  dev.event('feed', { item: d % 2 ? 'rice' : 'snack' }, seedTs(d, 12, 10));
  dev.event('play', { item: 'ball' }, seedTs(d, 19, 30));
  if (d % 3 === 0) dev.event('miss_you', {}, seedTs(d, 23, 0));
}
const seededUpTo = dev.seq;

fs.mkdirSync(SHOTS, { recursive: true });
const profile = fs.mkdtempSync(path.join(os.tmpdir(), 'companion-e2e-'));
const browser = await puppeteer.launch({
  executablePath: CHROME,
  headless: !process.env.HEADFUL,
  userDataDir: profile,
  args: ['--use-fake-ui-for-media-stream', '--use-fake-device-for-media-stream', '--autoplay-policy=no-user-gesture-required',
    '--disable-audio-output', // fake, realtime-paced audio sink: without a sound card the WebAudio clock crawls
    '--no-first-run', '--lang=zh-CN'],
});
const consoleErrors = [];
const consoleAll = [];

async function newPage() {
  const page = await browser.newPage();
  await page.setViewport({ width: 390, height: 844, deviceScaleFactor: 2, isMobile: true });
  await page.setBypassServiceWorker(true);
  await page.setRequestInterception(true);
  page.on('request', (req) => {
    if (req.url() === MQTT_CDN) req.respond({ status: 200, contentType: 'text/javascript', body: fs.readFileSync(MQTT_LOCAL) });
    else req.continue();
  });
  page.on('console', (m) => { consoleAll.push(m.type() + ': ' + m.text()); if (m.type() === 'error') consoleErrors.push(m.text()); });
  page.on('pageerror', (e) => consoleErrors.push(String(e)));
  await page.evaluateOnNewDocument(() => {
    window.__vib = [];
    navigator.vibrate = (p) => { window.__vib.push(p); return true; };
  });
  return page;
}
const page = await newPage();
const $text = (sel) => page.$eval(sel, (e) => e.textContent.trim()).catch(() => '');
const tab = (t) => page.click(`.tab[data-tab="${t}"]`);
const bubble = (id) => page.$eval(`.msg[data-id="${id}"]`, (e) => ({ status: e.dataset.status, meta: e.querySelector('.meta').textContent, cls: e.className })).catch(() => null);
const shot = async (name) => { await sleep(350); await page.screenshot({ path: path.join(SHOTS, name + '.png') }); };
const lastDelivered = (ms = 8000) => quiet(new Promise((r, j) => {
  const t = setTimeout(async () => j(new Error('device got nothing delivered; toast=' + (await $text('#toast')))), ms);
  dev.once('delivered', (id, rec) => { clearTimeout(t); r({ id, rec }); });
}));
function quiet(p) { p.catch(() => {}); return p; } // awaited later; don't crash if the step fails first
const ensureTextMode = async () => { if (await page.$eval('#chat-input', (e) => e.hidden)) await page.click('#btn-mode'); };

console.log('\nRunning checks:');

await check('config page → save → MQTT connected', async () => {
  await page.goto(BASE);
  await page.waitForSelector('#config[open]', { timeout: 5000 });
  await shot('00-config');
  await page.type('#cfg-broker', WS_URL);
  await page.$eval('#cfg-pet', (e) => { e.value = ''; });
  await page.type('#cfg-pet', PET);
  await Promise.all([page.waitForNavigation(), page.click('#config-form button[type=submit]')]);
  await page.waitForSelector('body[data-conn="connected"]', { timeout: 8000 });
  const cfg = await page.evaluate(() => JSON.parse(localStorage.getItem('companion.config.v2')));
  assert(cfg.broker === WS_URL && cfg.petId === PET, 'config not persisted');
  return 'localStorage companion.config.v2 saved';
});

await check('device online (retained online=1 + fresh status heartbeat)', async () => {
  await page.waitForSelector('body[data-online="1"]', { timeout: 8000 });
  assert((await $text('#peer-text')) === '设备在线', 'top pill not 在线');
  return await $text('#peer-text');
});

await check('initial log/req backfill pages > 20 events', async () => {
  await waitFor(() => page.evaluate(() => window.__companion.S.lastSeq), 8000, 'lastSeq');
  await waitFor(async () => (await page.evaluate(() => window.__companion.S.events.size)) === dev.ring.length, 8000, 'all events');
  const req = dev.logReqs[0];
  assert(req && req.since_seq === 0, 'first log/req since_seq should be 0, got ' + JSON.stringify(req));
  const lastSeq = await page.evaluate(() => window.__companion.S.lastSeq);
  assert(lastSeq === seededUpTo, `lastSeq ${lastSeq} != ${seededUpTo}`);
  return `${dev.ring.length} events in ${Math.ceil(dev.ring.length / 20)} batches, lastSeq=${lastSeq}`;
});

let textId;
await check('send text → 发送中 → 已送达 → 已读', async () => {
  const got = lastDelivered();
  await page.type('#chat-input', '晚上吃了啥');
  await page.click('#btn-send');
  const { id, rec } = await got;
  textId = id;
  const m = rec.meta;
  assert(/^p_[0-9a-z]+_[0-9a-z]{4}$/.test(id) && id.length <= 23, 'bad id ' + id);
  assert(m.type === 'text' && m.text === '晚上吃了啥' && m.show_at === 0 && near(m.ts, nowSec(), 5), 'bad meta ' + JSON.stringify(m));
  await waitFor(async () => (await bubble(id))?.status === 'delivered', 5000, '已送达');
  assert((await bubble(id)).meta.includes('已送达'), 'label 已送达 missing');
  dev.open(id);
  await waitFor(async () => (await bubble(id))?.status === 'read', 5000, '已读');
  assert((await bubble(id)).meta.includes('已读'), 'label 已读 missing');
  return `id=${id}`;
});

await check('hold-to-record voice → WUF2 8 kHz frames → 已送达 → 已听', async () => {
  await page.click('#btn-mode');
  const box = await (await page.$('#btn-hold')).boundingBox();
  const got = lastDelivered();
  await page.mouse.move(box.x + box.width / 2, box.y + box.height / 2);
  await page.mouse.down();
  await sleep(1200);
  await page.screenshot({ path: path.join(SHOTS, '02-chat-recording.png') });
  await sleep(1300);
  await page.mouse.up();
  const { id, rec } = await got;
  const m = rec.meta, fr = rec.frames;
  assert(m.type === 'voice' && m.sr === 8000 && m.chunks === fr.length, `meta ${JSON.stringify(m)} vs ${fr.length} frames`);
  assert(m.dur_ms >= 1800 && m.dur_ms <= 3500, 'dur_ms ' + m.dur_ms);
  const seqs = fr.map((f) => f.seq).sort((a, b) => a - b);
  assert(seqs.every((s, i) => s === i), 'seq not 0..n-1');
  for (const f of fr) {
    assert(f.sr === 8000 && f.ch === 1 && f.bits === 16 && f.total === m.chunks && f.id === id, 'bad header ' + JSON.stringify(f));
    assert(f.samples <= 1024 && f.samples > 0, 'chunk samples ' + f.samples);
  }
  assert(fr.slice(0, -1).every((f) => f.samples === 1024), 'non-final chunk shorter than 1024');
  const samples = fr.reduce((a, f) => a + f.samples, 0);
  assert(near(samples, (m.dur_ms * 8000) / 1000, 8), `samples ${samples} vs dur ${m.dur_ms}`);
  assert(Math.max(...fr.map((f) => f.peak)) > 500, 'recording is silent');
  await waitFor(async () => (await bubble(id))?.status === 'delivered', 5000, '已送达');
  dev.open(id);
  await waitFor(async () => (await bubble(id))?.status === 'played', 5000, '已听');
  assert((await bubble(id)).meta.includes('已听'), 'label 已听 missing');
  await ensureTextMode();
  return `${fr.length} frames, ${m.dur_ms} ms, ${samples} samples @8k`;
});

await check('scheduled send carries show_at + 「定时 · 明早 08:00」', async () => {
  await ensureTextMode();
  await page.click('#btn-sched');
  const t = new Date(); t.setDate(t.getDate() + 1); t.setHours(8, 0, 0, 0);
  const expect = Math.floor(t / 1000);
  const got = lastDelivered();
  await page.type('#chat-input', '早安，记得吃早饭');
  await page.click('#btn-send');
  const { id, rec } = await got;
  assert(rec.meta.show_at === expect, `show_at ${rec.meta.show_at} != ${expect}`);
  const b = await bubble(id);
  assert(b.meta.includes('定时 · 明早 08:00'), 'bubble meta: ' + b.meta);
  assert(await page.$eval('#sched-row', (e) => e.hidden), 'schedule row should reset');
  return `show_at=${expect}`;
});

await check('device text (quick reply) arrives → receipt/to-pet read auto-sent', async () => {
  const id = dev.quickReply('收到啦');
  await page.waitForSelector(`.msg.in[data-id="${id}"]`, { timeout: 5000 });
  await waitFor(() => dev.myReceipts.find((r) => r.id === id && r.status === 'read'), 5000, 'read receipt');
  return id;
});

await check('device voice 16 kHz shuffled chunks → assembled → play sends played', async () => {
  const v = dev.sendVoice(2100, { order: 'shuffled' });
  await page.waitForSelector(`.msg.in.voice[data-id="${v.id}"]`, { timeout: 5000 });
  const m = await page.evaluate((id) => { const m = window.__companion.S.msgs.get(id); return { n: m.pcm.byteLength / 2, sr: m.sr, partial: m.partial }; }, v.id);
  assert(m.n === v.samples && m.sr === 16000 && !m.partial, 'assembled ' + JSON.stringify(m));
  assert(!dev.myReceipts.find((r) => r.id === v.id), 'played receipt before play');
  await page.click(`.msg[data-id="${v.id}"] .bubble`);
  await waitFor(() => dev.myReceipts.find((r) => r.id === v.id && r.status === 'played'), 5000, 'played receipt');
  return `${v.total} chunks, ${m.n} samples`;
});

await check('late duplicate (silent) chunks for a complete device voice are ignored', async () => {
  const v = dev.sendVoice(1200);
  await page.waitForSelector(`.msg.in.voice[data-id="${v.id}"]`, { timeout: 5000 });
  const peak = () => page.evaluate((id) => Math.max(...new Int16Array(window.__companion.S.msgs.get(id).pcm).map(Math.abs)), v.id);
  const before = await peak();
  dev.sendVoice(1200, { id: v.id, silent: true });
  await sleep(1000);
  const after = await peak();
  assert(before > 1000 && after === before, `peak ${before} -> ${after}`);
  return `peak ${after} kept`;
});

await check('device voice chunks-first with a missing chunk → partial after 10 s timeout', async () => {
  const v = dev.sendVoice(1600, { order: 'chunks-first', drop: [1] });
  await sleep(1500);
  assert(!(await page.$(`.msg[data-id="${v.id}"]`)), 'should wait for missing chunk');
  await page.waitForSelector(`.msg.in.voice[data-id="${v.id}"]`, { timeout: 12000 });
  const m = await page.evaluate((id) => { const m = window.__companion.S.msgs.get(id); return { n: m.pcm.byteLength / 2, partial: m.partial }; }, v.id);
  assert(m.partial && m.n === v.samples, 'expected partial w/ silence fill ' + JSON.stringify(m));
  assert((await bubble(v.id)).meta.includes('部分丢失'), 'no partial label');
  return `${m.n} samples (1 chunk silence-filled)`;
});
await shot('01-chat');

async function presenceCheck(label, click, expectFn) {
  await check(label, async () => {
    const before = dev.presenceLog.length;
    await click();
    await waitFor(() => dev.presenceLog.length > before, 5000, 'presence publish');
    const r = await getRetained(TCP_URL, `pet/${PET}/presence`);
    assert(r.retain, 'presence not retained');
    const err = expectFn(r.json);
    if (err) throw new Error(err + ' got ' + JSON.stringify(r.json));
    return JSON.stringify(r.json);
  });
}
await tab('me');
await presenceCheck('presence eat (default 60 min, retained)', () => page.click('.act[data-act="eat"]'), (p) =>
  p.mode === 'sync' && p.act === 'eat' && p.label === '我在吃饭' && near(p.since, nowSec(), 5) && p.until === p.since + 3600 ? null : 'bad eat');
await check('status page shows syncing state + remaining time', async () => {
  const t = await $text('#now-label'), r = await $text('#now-remain');
  assert(t === '我在吃饭' && /还剩 (59|60) 分钟|还剩 1 小时 0 分/.test(r), `${t} / ${r}`);
  assert(await page.$('.act.on[data-act="eat"]'), 'eat button not highlighted');
  return `${t} · ${r}`;
});
await shot('03-me');
await presenceCheck('presence work (manual → until 0)', () => page.click('.act[data-act="work"]'), (p) =>
  p.act === 'work' && p.label === '我在上班' && p.until === 0 ? null : 'bad work');
await presenceCheck('presence sleep (until next 08:00)', () => page.click('.act[data-act="sleep"]'), (p) => {
  const t = new Date(); t.setHours(8, 0, 0, 0); if (t <= new Date()) t.setDate(t.getDate() + 1);
  return p.act === 'sleep' && p.until === Math.floor(t / 1000) ? null : 'bad sleep until';
});
await presenceCheck('duration override 15 min on music', async () => { await page.click('.chip[data-dur="15"]'); await page.click('.act[data-act="music"]'); },
  (p) => p.act === 'music' && p.until - p.since === 900 ? null : 'bad override');
await presenceCheck('自由模式', async () => { await page.click('.chip[data-dur=""]'); await page.click('#btn-free'); },
  (p) => p.mode === 'free' && near(p.since, nowSec(), 5) && p.act === undefined ? null : 'bad free');
await check('device anim follows presence', async () => {
  await page.click('.act[data-act="code"]');
  await waitFor(async () => (await $text('#dev-anim')).includes('敲代码'), 5000, 'anim 敲代码 on device page');
  return await $text('#dev-anim');
});

// URL quick-sync, each in a fresh tab like a Shortcut would open it
for (const [q, expectFn] of [
  ['?act=eat', (p) => p.act === 'eat' && p.until === p.since + 3600],
  ['?act=work&dur=0', (p) => p.act === 'work' && p.until === 0],
  ['?act=commute&dur=25', (p) => p.act === 'commute' && p.until === p.since + 1500],
  ['?act=free', (p) => p.mode === 'free'],
]) {
  await check(`URL quick-sync ${q}`, async () => {
    const pg = await newPage();
    const before = dev.presenceLog.length;
    await pg.goto(BASE + q);
    await pg.waitForSelector('#quick[data-state="done"]', { timeout: 8000 });
    const title = await pg.$eval('#quick-title', (e) => e.textContent);
    assert(title.includes('已同步'), 'overlay: ' + title);
    if (q === '?act=work&dur=0') await pg.screenshot({ path: path.join(SHOTS, '07-quick-sync.png') });
    assert(!(await pg.evaluate(() => location.search)), 'query not cleared');
    await waitFor(() => dev.presenceLog.length > before, 3000, 'presence at device');
    const r = await getRetained(TCP_URL, `pet/${PET}/presence`);
    assert(r.retain && expectFn(r.json), 'retained ' + JSON.stringify(r.json));
    await pg.close();
    return JSON.stringify(r.json);
  });
}

await check('timeline: lost realtime events backfilled via log/req (gap → paging)', async () => {
  const reqs = dev.logReqs.length;
  const pageSeq = await page.evaluate(() => window.__companion.S.lastSeq);
  const lostFrom = dev.seq;
  for (let i = 0; i < 24; i++) dev.fire(i % 2 ? 'poke' : 'pat', {}, { silent: true, ts: nowSec() - 3000 + i * 10 });
  for (let i = 0; i < 3; i++) dev.fire('pat', {}, { silent: true, ts: nowSec() - 60 + i });
  dev.fire('feed', { item: 'snack' }); // realtime, seq gap → PWA must request since lastSeq
  await waitFor(() => dev.logReqs.length > reqs, 5000, 'log/req');
  const req = dev.logReqs[reqs];
  assert(req.since_seq === pageSeq && pageSeq >= lostFrom - 30, `since_seq ${req.since_seq} vs page lastSeq ${pageSeq}`);
  await waitFor(async () => (await page.evaluate(() => window.__companion.S.lastSeq)) === dev.seq, 5000, 'caught up');
  const n = await page.evaluate(() => window.__companion.S.events.size);
  assert(n === dev.ring.length, `events ${n} vs ring ${dev.ring.length}`);
  return `since_seq=${req.since_seq}, now ${n} events`;
});

await check('timeline renders Chinese text + merges consecutive (×3)', async () => {
  await tab('log');
  assert(await page.$eval('#badge-log', (e) => e.hidden), 'log badge still shown on log tab');
  const items = await page.$$eval('#timeline .ev', (els) => els.map((e) => e.textContent.replace(/\s+/g, ' ').trim()));
  assert(items[0].includes('给你吃了零食'), 'newest first: ' + items[0]);
  assert(items[1].includes('她摸了摸你的头 ×3'), 'merge: ' + items[1]);
  assert(items.some((t) => t.includes('她拍了拍你')), 'poke text');
  assert(items.some((t) => t.includes('她说想你了')), 'miss text');
  assert(await page.$$eval('#timeline .day', (d) => d.map((x) => x.textContent).includes('昨天')), 'day headers');
  return `${items.length} rows; "${items[1]}"`;
});
await shot('05-log-timeline');

await check('weekly report counts per type + daily bars', async () => {
  await page.click('.seg-btn[data-seg="report"]');
  const start = new Date(); start.setHours(0, 0, 0, 0); start.setDate(start.getDate() - 6);
  const exp = {};
  let total = 0;
  for (const e of dev.ring) if (e.type !== 'boot' && e.ts * 1000 >= +start) { exp[e.type] = (exp[e.type] || 0) + 1; total++; }
  const ui = Object.fromEntries(await page.$$eval('#report-types li', (els) => els.map((e) => [e.dataset.type, +e.querySelector('b').textContent])));
  for (const [k, v] of Object.entries(exp)) assert(ui[k] === v, `${k}: ui ${ui[k]} vs ${v}`);
  const bars = await page.$$eval('#report-chart .col small', (els) => els.map((e) => +e.textContent || 0));
  assert(bars.length === 7 && bars.reduce((a, b) => a + b, 0) === total, 'bars ' + bars);
  const summary = await $text('#report-summary');
  assert(summary.includes(`${total} 次`), summary);
  return summary;
});
await shot('06-log-report');

await check('XSS: hostile event type / reply text / stats are escaped', async () => {
  dev.fire('x"><img src=x onerror=window.__xss=1>');
  dev.fire('reply_sent', { id: 'd_x', text: '<img src=x onerror=window.__xss=2>' });
  dev.stats.food = '<img src=x onerror=window.__xss=3>';
  dev.pubStatus();
  await waitFor(async () => (await page.evaluate(() => window.__companion.S.lastSeq)) === dev.seq, 5000, 'events stored');
  await tab('log'); await page.click('.seg-btn[data-seg="timeline"]');
  await sleep(300);
  const r = await page.evaluate(() => ({
    xss: window.__xss, imgs: document.querySelectorAll('#timeline img, #dev-stats img, #report-types img').length,
    food: document.querySelector('#dev-stats .bar-row b').textContent,
    types: [...window.__companion.S.events.values()].filter((e) => e.type === 'unknown').length,
  }));
  assert(r.xss === undefined && r.imgs === 0, JSON.stringify(r));
  assert(r.food === '--' && r.types === 1, JSON.stringify(r));
  dev.stats.food = 33; dev.pubStatus();
  return 'no script ran, no <img> injected; bad type stored as "unknown"';
});

await check('log backfill: a lost middle batch is re-requested (no hole)', async () => {
  const reqs = dev.logReqs.length;
  for (let i = 0; i < 50; i++) dev.fire('pat', {}, { silent: true });
  dev.dropLogBatches = new Set([1]);
  dev.fire('wake'); // realtime, gap -> log/req -> batches 0,(1 lost),2
  await waitFor(async () => (await page.evaluate(() => window.__companion.S.lastSeq)) === dev.seq, 8000, 'caught up');
  const n = await page.evaluate(() => window.__companion.S.events.size);
  assert(n === dev.ring.length, `events ${n} vs ring ${dev.ring.length}`);
  assert(dev.logReqs.length - reqs >= 2, 'expected a re-request, got ' + (dev.logReqs.length - reqs));
  return `${dev.logReqs.length - reqs} log/req, ${n} events, since_seq ${dev.logReqs.slice(reqs).map((q) => q.since_seq).join(' → ')}`;
});

await check('想你 alert: banner + vibrate → 我也想你 sends miss_back', async () => {
  await tab('chat');
  dev.fire('miss_you');
  await page.waitForSelector('#miss-banner:not([hidden])', { timeout: 5000 });
  const vib = await page.evaluate(() => window.__vib.length);
  assert(vib > 0, 'navigator.vibrate not called');
  await shot('08-miss-you');
  const n = dev.cmds.length;
  await page.click('#btn-miss-back');
  await waitFor(() => dev.cmds.slice(n).find((c) => c.cmd === 'miss_back'), 5000, 'miss_back');
  await page.waitForSelector('#miss-banner[hidden]', { timeout: 3000 });
  return 'cmd {"cmd":"miss_back"}';
});

await check('拍一拍 sends poke cmd', async () => {
  await tab('device');
  const n = dev.cmds.length;
  await page.click('#btn-poke');
  await waitFor(() => dev.cmds.slice(n).find((c) => c.cmd === 'poke'), 5000, 'poke');
  return JSON.stringify(dev.cmds[dev.cmds.length - 1]);
});

await check('device page: battery / rssi / stats / unread / last interaction', async () => {
  dev.battery = 64; dev.stats.food = 33; dev.pubStatus();
  await waitFor(async () => (await $text('#dev-batt')) === '64%', 5000, 'battery 64%');
  const bars = await page.$$eval('#dev-stats .bar-row b', (els) => els.map((e) => e.textContent));
  assert(bars[0] === '33' && bars.length === 4, 'stats ' + bars);
  const rssi = await $text('#dev-rssi'), last = await $text('#dev-last'), unread = await $text('#dev-unread');
  assert(rssi.includes('-55') && last === '刚刚' && /^\d+$/.test(unread), `${rssi} ${last} ${unread}`);
  return `电量 64% · 信号 ${rssi} · 未读 ${unread} · 最后互动 ${last}`;
});
await shot('04-device');

let msgCount;
await check('history persists across reload (IndexedDB), log/req resumes from last seq', async () => {
  await tab('chat');
  msgCount = await page.$$eval('.msg', (e) => e.length);
  const reqs = dev.logReqs.length;
  await page.reload();
  await page.waitForSelector('body[data-conn="connected"]', { timeout: 8000 });
  const after = await page.$$eval('.msg', (e) => e.length);
  assert(after === msgCount, `msgs ${after} vs ${msgCount}`);
  const voiceOk = await page.evaluate(() => [...window.__companion.S.msgs.values()].filter((m) => m.type === 'voice').every((m) => m.pcm && m.pcm.byteLength > 0));
  assert(voiceOk, 'voice PCM not persisted');
  await waitFor(() => dev.logReqs.length > reqs, 5000, 'log/req after reload');
  assert(dev.logReqs[reqs].since_seq === dev.seq, `since_seq ${dev.logReqs[reqs].since_seq} vs ${dev.seq}`);
  return `${after} messages, since_seq=${dev.logReqs[reqs].since_seq}`;
});

await check('offline outbox: queued while broker down, survives reload, flushed after restart', async () => {
  await broker.down();
  await page.waitForSelector('body:not([data-conn="connected"])', { timeout: 8000 });
  await page.type('#chat-input', '断网时写的');
  await page.click('#btn-send');
  const id = await page.evaluate(() => [...window.__companion.S.msgs.values()].filter((m) => m.dir === 'out').sort((a, b) => a.ts - b.ts).pop().id);
  await waitFor(async () => (await bubble(id))?.meta.includes('等待网络'), 3000, '等待网络 label');
  await shot('09-chat-offline');
  await page.reload();
  await page.waitForSelector(`.msg[data-id="${id}"]`, { timeout: 5000 });
  assert((await bubble(id)).meta.includes('等待网络'), 'queued state lost on reload');
  const got = new Promise((r) => { const f = (i) => { if (i === id) { dev.off('delivered', f); r(); } }; dev.on('delivered', f); });
  await broker.up();
  await page.waitForSelector('body[data-conn="connected"]', { timeout: 10000 });
  await got;
  await waitFor(async () => (await bubble(id))?.status === 'delivered', 5000, '已送达 after flush');
  const left = await page.evaluate(async () => (await new Promise((r) => { const q = indexedDB.open('companion-e2e01'); q.onsuccess = () => { const c = q.result.transaction('outbox').objectStore('outbox').count(); c.onsuccess = () => r(c.result); }; })));
  assert(left === 0, 'outbox not empty: ' + left);
  return id;
});

await check('device seq reset (log wiped) → phone clears and backfills', async () => {
  dev.ring = []; dev.seq = 3;
  dev.event('boot', { fw: '2.0.0-mock' }); dev.event('pat'); dev.event('pat');
  dev.pubStatus(); // last_event_seq 6 < phone lastSeq
  await waitFor(async () => {
    const r = await page.evaluate(() => [window.__companion.S.lastSeq, window.__companion.S.events.size]);
    return r[0] === 6 && r[1] === 3;
  }, 8000, 'lastSeq 6 with 3 events');
  return 'lastSeq 6, 3 events';
});

await check('low_battery event + device low-batt highlight + #cfg hash import', async () => {
  dev.status.battery = 12; dev.status.charging = false;
  dev.pubStatus();
  dev.event('low_battery', { battery: 12 });
  await tab('device');
  await waitFor(async () => page.$eval('#dev-batt', (e) => e.closest('.tile')?.classList.contains('tile-warn')), 5000, 'tile-warn');
  await tab('log');
  await waitFor(async () => (await page.$$eval('#timeline .ev', (els) => els.map((e) => e.textContent))).some((t) => t.includes('电量偏低')), 5000, 'low_battery row');
  // Test #cfg= one-tap config import in a fresh page
  const hash = await page.evaluate(async () => {
    const P = await import('./protocol.js');
    return P.encodeCfgHash({ broker: window.__companion.S.cfg.broker, username: '', password: '', petId: 'e2e01', who: '她' });
  });
  const pg2 = await browser.newPage();
  await pg2.setBypassServiceWorker(true);
  await pg2.setRequestInterception(true);
  pg2.on('request', (req) => {
    if (req.url() === MQTT_CDN) req.respond({ status: 200, contentType: 'text/javascript', body: fs.readFileSync(MQTT_LOCAL) });
    else req.continue();
  });
  await pg2.goto(BASE + '#cfg=' + hash);
  await pg2.waitForSelector('body[data-conn="connected"]', { timeout: 8000 });
  const hAfter = await pg2.evaluate(() => location.hash);
  assert(hAfter === '', 'hash not stripped: ' + hAfter);
  await pg2.close();
  dev.status.battery = 84;
  dev.pubStatus();
  return 'tile-warn + timeline + #cfg= stripped';
});

await check('service worker serves the shell offline (incl. URL with query)', async () => {
  const pg = await browser.newPage();
  await pg.setViewport({ width: 390, height: 844 });
  await pg.goto(BASE);
  await pg.evaluate(() => navigator.serviceWorker.ready);
  await pg.reload(); // now controlled -> shell cached by the fetch handler too
  await pg.waitForFunction(() => !!navigator.serviceWorker.controller, { timeout: 5000 });
  await web.down();
  try {
    await pg.goto(BASE + '?tab=device'); // query must not miss the cache (?act= links work the same way)
    assert(await pg.$('#chat-list'), 'shell not served from cache');
    const css = await pg.evaluate(() => getComputedStyle(document.body).display);
    assert(css === 'flex', 'style.css not served from cache');
    const missing = await pg.evaluate(async () => (await fetch('/nope.js').catch(() => null))?.status);
    assert(missing === 503, 'uncached file should give 503, got ' + missing);
  } finally {
    await web.up();
    await pg.close();
  }
  return 'index.html?tab=… + style.css from cache, uncached → 503';
});

await check('device offline via LWT online=0 → indicator 离线', async () => {
  dev.c.options.reconnectPeriod = 0;
  dev.c.stream.destroy(); // ungraceful → broker publishes will "0"
  clearInterval(dev.hb);
  await page.waitForSelector('body[data-online="0"]', { timeout: 8000 });
  return await $text('#peer-text');
});

await check('dark mode renders', async () => {
  await page.emulateMediaFeatures([{ name: 'prefers-color-scheme', value: 'dark' }]);
  await tab('chat');
  await shot('10-chat-dark');
  await tab('device');
  await shot('11-device-dark');
  await tab('me');
  await shot('12-me-dark');
  const bg = await page.evaluate(() => getComputedStyle(document.body).backgroundColor);
  assert(bg === 'rgb(16, 20, 24)', bg);
  return bg;
});

await check('no console errors', async () => {
  const errs = consoleErrors.filter((e) => !/ERR_CONNECTION_REFUSED|WebSocket connection to/.test(e));
  assert(!errs.length, errs.slice(0, 3).join(' | '));
  return `${consoleErrors.length} ignored (expected ws refusals during outage)`;
});

// ---------------- report ----------------
const w = Math.max(...results.map((r) => r.name.length));
console.log('\n' + '─'.repeat(w + 20));
for (const r of results) console.log(`${r.ok ? 'PASS' : 'FAIL'}  ${r.name.padEnd(w)}  ${String(r.ms).padStart(6)} ms`);
const failed = results.filter((r) => !r.ok).length;
console.log('─'.repeat(w + 20));
console.log(`${results.length - failed}/${results.length} passed${failed ? `, ${failed} FAILED` : ''}   screenshots: ${SHOTS}`);

if (!process.env.KEEP) {
  await browser.close();
  try { await dev.stop(); } catch {}
  fs.rmSync(profile, { recursive: true, force: true });
  process.exit(failed ? 1 : 0);
}
