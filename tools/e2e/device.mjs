// device.mjs — cross-integration test with the REAL device:
//   real PWA (web/, headless Chrome) ⇄ local aedes (WS + TCP) ⇄ tools/device-probe/bridge.js ⇄ M5StickS3 over USB
// The device must run the bench build:  pio run -e bridge -t upload
// Device buttons are driven with the bench-only cmd {"cmd":"_btn"} (same button FSMs as real presses).
// Usage: npm run test:device   (env: CHROME, HEADFUL=1, PORT=/dev/ttyACM0, VERBOSE=1)
import http from 'node:http';
import net from 'node:net';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { createRequire } from 'node:module';
import { fileURLToPath } from 'node:url';
import { Aedes } from 'aedes';
import { WebSocketServer, createWebSocketStream } from 'ws';
import mqtt from 'mqtt';
import puppeteer from 'puppeteer-core';

const HERE = path.dirname(fileURLToPath(import.meta.url));
const WEB = path.resolve(HERE, '../../web');
const SHOTS = path.join(HERE, 'out/device');
const CHROME = process.env.CHROME || '/usr/bin/google-chrome';
const MQTT_CDN = 'https://unpkg.com/mqtt@5.15.2/dist/mqtt.min.js';
const MQTT_LOCAL = path.join(HERE, 'node_modules/mqtt/dist/mqtt.min.js');
const require = createRequire(import.meta.url);
const probeDir = path.resolve(HERE, '../device-probe');
const { readSecrets } = require(path.join(probeDir, 'common.js'));
const PET = readSecrets().petId;             // bridge.js uses the same id (never printed beyond the topic)
const TCP_PORT = 18830;                      // common.js LOCAL_PORT, used by bridge.js with PROBE_LOCAL
setTimeout(() => { console.log('WATCHDOG: suite exceeded 15 min'); process.exit(2); }, 900000).unref();
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const nowSec = () => Math.floor(Date.now() / 1000);

// ---------------- infrastructure ----------------
const freePort = () => new Promise((r) => { const s = net.createServer().listen(0, () => { const p = s.address().port; s.close(() => r(p)); }); });
const aedes = await Aedes.createBroker();
const wsPort = await freePort();
const tcp = net.createServer(aedes.handle);
const wsHttp = http.createServer();
new WebSocketServer({ server: wsHttp }).on('connection', (ws, req) => aedes.handle(createWebSocketStream(ws), req));
await Promise.all([new Promise((r) => tcp.listen(TCP_PORT, '127.0.0.1', r)), new Promise((r) => wsHttp.listen(wsPort, r))]);
const WS_URL = `ws://localhost:${wsPort}`;

const types = { '.html': 'text/html; charset=utf-8', '.js': 'text/javascript; charset=utf-8', '.css': 'text/css; charset=utf-8',
  '.png': 'image/png', '.svg': 'image/svg+xml', '.webmanifest': 'application/manifest+json', '.json': 'application/json' };
const web = http.createServer((req, res) => {
  let p = decodeURIComponent(new URL(req.url, 'http://x').pathname);
  if (p.endsWith('/')) p += 'index.html';
  const f = path.join(WEB, p);
  if (!f.startsWith(WEB) || !fs.existsSync(f)) { res.writeHead(404); res.end(); return; }
  res.writeHead(200, { 'content-type': types[path.extname(f)] || 'application/octet-stream', 'cache-control': 'no-store' });
  fs.createReadStream(f).pipe(res);
});
await new Promise((r) => web.listen(0, r));
const BASE = `http://localhost:${web.address().port}/`;

process.env.PROBE_LOCAL = '1';
const devlog = [];
const bridge = require(path.join(probeDir, 'bridge.js')).start({
  port: process.env.PORT || '/dev/ttyACM0',
  log: (l) => { devlog.push(l); if (process.env.VERBOSE) console.log('    [dev] ' + l); },
});

// monitor = test's own view of the wire (status, events, receipts both ways)
const base = `pet/${PET}/`;
const mon = mqtt.connect(`mqtt://127.0.0.1:${TCP_PORT}`, { clientId: 'e2e-monitor' });
let status = null;
const wire = [];
mon.on('connect', () => mon.subscribe(base + '#', { qos: 1 }));
mon.on('message', (t, p, pk) => {
  const sfx = t.slice(base.length);
  let json = null;
  if (!sfx.startsWith('voice/') && sfx !== '_shot') { try { json = JSON.parse(p.toString()); } catch {} }
  if (sfx === 'status' && json) status = json;
  wire.push({ sfx, json, t: Date.now(), retain: pk.retain, len: p.length });
});
const cmd = (o) => new Promise((r) => mon.publish(base + 'cmd', JSON.stringify(o), { qos: 1 }, r));
const btn = (b, ms = 120, n = 1) => cmd({ cmd: '_btn', b, ms, n });
const seen = (pred, since) => wire.find((m) => m.t >= since && pred(m));

async function waitFor(fn, ms = 8000, what = 'condition') {
  const t0 = Date.now();
  for (;;) {
    const v = await fn();
    if (v) return v;
    if (Date.now() - t0 > ms) throw new Error(`timeout waiting for ${what}`);
    await sleep(100);
  }
}
const devStatus = (pred, ms, what) => { const t0 = Date.now(); return waitFor(() => seen((m) => m.sfx === 'status' && m.json && pred(m.json), t0), ms, what); };

// ---------------- bookkeeping ----------------
const results = [];
async function check(name, fn) {
  const t0 = Date.now();
  try {
    const detail = await fn();
    results.push({ name, ok: true, ms: Date.now() - t0 });
    console.log(`  ✔ ${name}${detail ? '  — ' + detail : ''}`);
  } catch (e) {
    results.push({ name, ok: false, ms: Date.now() - t0 });
    console.log(`  ✘ ${name}  — ${e.message}`);
  }
}
function assert(c, msg) { if (!c) throw new Error(msg); }

// ---------------- browser ----------------
fs.mkdirSync(SHOTS, { recursive: true });
const profile = fs.mkdtempSync(path.join(os.tmpdir(), 'companion-dev-'));
const browser = await puppeteer.launch({
  executablePath: CHROME, headless: !process.env.HEADFUL, userDataDir: profile,
  args: ['--use-fake-ui-for-media-stream', '--use-fake-device-for-media-stream', '--autoplay-policy=no-user-gesture-required',
    '--disable-audio-output', '--no-first-run', '--lang=zh-CN'],
});
const consoleErrors = [];
const page = await browser.newPage();
await page.setViewport({ width: 390, height: 844, deviceScaleFactor: 2, isMobile: true });
await page.setBypassServiceWorker(true);
await page.setRequestInterception(true);
page.on('request', (req) => {
  if (req.url() === MQTT_CDN) req.respond({ status: 200, contentType: 'text/javascript', body: fs.readFileSync(MQTT_LOCAL) });
  else req.continue();
});
page.on('console', (m) => { if (m.type() === 'error') consoleErrors.push(m.text()); });
page.on('pageerror', (e) => consoleErrors.push(String(e)));
await page.evaluateOnNewDocument(() => { window.__vib = []; navigator.vibrate = (p) => { window.__vib.push(p); return true; }; });
const $text = (sel) => page.$eval(sel, (e) => e.textContent.trim()).catch(() => '');
const tab = (t) => page.click(`.tab[data-tab="${t}"]`);
const bubble = (id) => page.$eval(`.msg[data-id="${id}"]`, (e) => ({ status: e.dataset.status, meta: e.querySelector('.meta').textContent })).catch(() => null);
const shot = async (name) => { await sleep(300); await page.screenshot({ path: path.join(SHOTS, name + '.png') }); };
const S = (fn, arg) => page.evaluate(fn, arg);
const ensureTextMode = async () => { if (await page.$eval('#chat-input', (e) => e.hidden)) await page.click('#btn-mode'); };

// device helpers: get to PET page with nothing unread
// B double on PET would send miss_you, so only use it off the PET page
async function devToPet() {
  await btn('P'); await sleep(300);
  if (status?.page === 'pet') return;
  await btn('B', 100, 2);
  await devStatus((j) => j.page === 'pet', 5000, 'back to PET');
}
async function drainUnread() {
  for (let guard = 0; status && status.unread > 0 && guard < 60; guard++) {
    const before = status.unread;
    await btn('A');
    await sleep(2500);
    if (status.unread === before) { await btn('A'); await devStatus((j) => j.unread < before, 25000, 'voice played'); await btn('B', 100, 2); await sleep(800); }
  }
}

console.log(`broker tcp:${TCP_PORT} ws:${wsPort}  web:${BASE}\n\nRunning checks:`);

await check('device online via bridge (live status heartbeat)', async () => {
  await waitFor(() => wire.find((m) => m.sfx === 'status' && !m.retain), 30000, 'live status');
  return `fw ${status.fw}, last_event_seq ${status.last_event_seq}, unread ${status.unread}`;
});

await check('device prepared: PET page, nothing unread', async () => {
  await devToPet();
  await drainUnread();
  await devToPet();
  await devStatus((j) => j.page === 'pet' && j.unread === 0, 10000, 'pet & unread 0');
  return 'ok';
});

await check('PWA config → MQTT connected → device shown online', async () => {
  await page.goto(BASE);
  await page.waitForSelector('#config[open]', { timeout: 5000 });
  await page.type('#cfg-broker', WS_URL);
  await page.$eval('#cfg-pet', (e) => { e.value = ''; });
  await page.type('#cfg-pet', PET);
  await Promise.all([page.waitForNavigation(), page.click('#config-form button[type=submit]')]);
  await page.waitForSelector('body[data-conn="connected"]', { timeout: 8000 });
  await page.waitForSelector('body[data-online="1"]', { timeout: 15000 });
  return await $text('#peer-text');
});

await check('PWA log backfill from the real device (all pages, lastSeq = device last_event_seq)', async () => {
  const last = status.last_event_seq;
  await waitFor(async () => (await S(() => window.__companion.S.lastSeq)) >= last, 20000, 'lastSeq');
  const n = await S(() => window.__companion.S.events.size);
  assert(n >= Math.min(last, 512) - 1, `events ${n} vs device window ${Math.min(last, 512)}`);
  return `${n} events, lastSeq ${await S(() => window.__companion.S.lastSeq)}`;
});

await check('PWA text → device delivered → device A opens it → PWA 已读', async () => {
  await ensureTextMode();
  await page.type('#chat-input', '真机联调：晚上吃了啥');
  await page.click('#btn-send');
  const id = await waitFor(() => S(() => [...window.__companion.S.msgs.values()].filter((m) => m.dir === 'out' && m.type === 'text').sort((a, b) => a.ts - b.ts).pop()?.id), 3000, 'out msg');
  await waitFor(async () => (await bubble(id))?.status === 'delivered', 10000, '已送达');
  await devStatus((j) => j.unread === 1, 10000, 'device unread 1');
  await btn('A');
  await waitFor(async () => (await bubble(id))?.status === 'read', 10000, '已读');
  assert((await bubble(id)).meta.includes('已读'), 'label');
  await shot('01-text-read');
  await devToPet();
  return id;
});

await check('PWA hold-to-record voice → device delivered → device plays → PWA 已听', async () => {
  await page.click('#btn-mode');
  const box = await (await page.$('#btn-hold')).boundingBox();
  await page.mouse.move(box.x + box.width / 2, box.y + box.height / 2);
  await page.mouse.down(); await sleep(2200); await page.mouse.up();
  const id = await waitFor(() => S(() => [...window.__companion.S.msgs.values()].filter((m) => m.dir === 'out' && m.type === 'voice').sort((a, b) => a.ts - b.ts).pop()?.id), 5000, 'out voice');
  await waitFor(async () => (await bubble(id))?.status === 'delivered', 20000, '已送达');
  const t0 = Date.now();
  await btn('A'); await sleep(1500);       // opens the voice detail
  await btn('A');                          // play
  await waitFor(async () => (await bubble(id))?.status === 'played', 20000, '已听');
  const ev = seen((m) => m.sfx === 'event' && m.json?.type === 'played' && m.json.data.id === id, t0);
  assert(ev, 'no played event on the wire');
  await ensureTextMode();
  await shot('02-voice-played');
  await devToPet();
  return `${id}, device played ${ev.json.data.dur_ms} ms`;
});

for (const [act, anim] of [['eat', 'eat'], ['work', 'coding'], ['music', 'headphone'], ['sad', 'sad']]) {
  await check(`presence ${act} (PWA button) → device anim ${anim} → PWA device page`, async () => {
    await tab('me');
    await page.click(`.act[data-act="${act}"]`);
    await devStatus((j) => j.mode === 'sync' && j.act === act && j.anim === anim, 8000, 'device status');
    await tab('device');
    const zh = { eat: '吃饭', coding: '敲代码', headphone: '听歌', sad: '难过' }[anim];
    await waitFor(async () => (await $text('#dev-anim')).includes(zh), 10000, 'PWA #dev-anim');
    return await $text('#dev-anim');
  });
}
await check('自由模式 (PWA) → device mode free', async () => {
  await tab('me');
  await page.click('#btn-free');
  await devStatus((j) => j.mode === 'free', 8000, 'free');
  return 'free';
});

await check('拍一拍 (PWA) → device WAG', async () => {
  await tab('device');
  await page.click('#btn-poke');
  await devStatus((j) => j.anim === 'wag', 8000, 'anim wag');
  return 'anim wag';
});

await check('device pat (A on PET) → PWA timeline', async () => {
  await sleep(3500);   // let the poke reaction end
  const t0 = Date.now();
  await btn('A');
  const ev = await waitFor(() => seen((m) => m.sfx === 'event' && m.json?.type === 'pat', t0), 8000, 'pat on wire');
  await waitFor(() => S((s) => window.__companion.S.events.has(s), ev.json.seq), 8000, 'PWA stored pat');
  await tab('log');
  await waitFor(async () => (await page.$$eval('#timeline .ev', (els) => els.map((e) => e.textContent))).some((t) => t.includes('摸了摸')), 5000, 'timeline row');
  await shot('03-timeline');
  return `seq ${ev.json.seq}`;
});

await check('device 想你 (B double) → PWA banner + vibrate → 我也想你 → device PET anim', async () => {
  await tab('chat');
  await btn('B', 100, 2);
  await page.waitForSelector('#miss-banner:not([hidden])', { timeout: 8000 });
  assert((await S(() => window.__vib.length)) > 0, 'no vibrate');
  await shot('04-miss-banner');
  await sleep(3500);
  await page.click('#btn-miss-back');
  await page.waitForSelector('#miss-banner[hidden]', { timeout: 3000 });
  await devStatus((j) => j.anim === 'pet', 8000, 'anim pet');
  return 'miss_back → anim pet';
});

await check('device quick reply → PWA chat bubble + auto receipt/to-pet read', async () => {
  await sleep(5500);                               // let miss_back reaction end
  await devToPet();
  const t0 = Date.now();
  await btn('B'); await sleep(900);                // INBOX
  await btn('A'); await sleep(900);                // open newest
  await btn('B', 900); await sleep(1300);          // reply menu
  await btn('A');                                  // 收到啦
  const m = await waitFor(() => seen((x) => x.sfx === 'inbox/from-pet' && x.json?.type === 'text', t0), 8000, 'inbox/from-pet');
  await page.waitForSelector(`.msg.in[data-id="${m.json.id}"]`, { timeout: 8000 });
  assert((await $text(`.msg[data-id="${m.json.id}"] .bubble`)).includes('收到啦'), 'bubble text');
  await waitFor(() => seen((x) => x.sfx === 'receipt/to-pet' && x.json?.id === m.json.id && x.json.status === 'read', t0), 8000, 'receipt/to-pet read');
  await devToPet();
  return m.json.id;
});

await check('device voice (A hold 2.6 s) → PWA bubble, 16 kHz PCM of the right length, playable → receipt played', async () => {
  const t0 = Date.now();
  await btn('A', 2600);
  const meta = await waitFor(() => seen((x) => x.sfx === 'inbox/from-pet' && x.json?.type === 'voice', t0), 12000, 'voice meta');
  const id = meta.json.id;
  await page.waitForSelector(`.msg.in.voice[data-id="${id}"]`, { timeout: 15000 });
  const v = await S((i) => { const m = window.__companion.S.msgs.get(i); return { n: m.pcm.byteLength / 2, sr: m.sr, partial: m.partial,
    peak: Math.max(...new Int16Array(m.pcm).map(Math.abs)) }; }, id);
  assert(v.sr === 16000 && !v.partial, JSON.stringify(v));
  assert(Math.abs(v.n / 16 - meta.json.dur_ms) < 70, `pcm ${v.n} samples vs dur ${meta.json.dur_ms}`);
  assert(v.peak > 0, 'silent');
  await page.click(`.msg[data-id="${id}"] .bubble`);
  await waitFor(() => seen((x) => x.sfx === 'receipt/to-pet' && x.json?.id === id && x.json.status === 'played', t0), 12000, 'played receipt');
  assert(await page.$('#miss-banner[hidden]'), 'unexpected miss_you during the run');
  await shot('05-device-voice');
  return `${meta.json.dur_ms} ms, ${v.n} samples, peak ${v.peak}`;
});

await check('PWA reload → history kept, log/req resumes, catches up to device last_event_seq', async () => {
  const msgs = await page.$$eval('.msg', (e) => e.length);
  const t0 = Date.now();
  await page.reload();
  await page.waitForSelector('body[data-conn="connected"]', { timeout: 10000 });
  const req = await waitFor(() => seen((m) => m.sfx === 'log/req', t0), 10000, 'log/req');
  assert(req.json.since_seq > 0, 'since_seq ' + req.json.since_seq);
  await btn('A');   // one more device event after reload
  const ev = await waitFor(() => seen((m) => m.sfx === 'event' && m.json?.type === 'pat', t0), 8000, 'pat');
  await waitFor(async () => (await S(() => window.__companion.S.lastSeq)) === ev.json.seq, 10000, 'caught up');
  assert((await page.$$eval('.msg', (e) => e.length)) === msgs, 'messages lost');
  return `since_seq ${req.json.since_seq} → lastSeq ${ev.json.seq}`;
});

await check('device page shows real battery / stats / unread', async () => {
  await tab('device');
  await waitFor(async () => /\d+%/.test(await $text('#dev-batt')), 10000, 'battery');
  const bars = await page.$$eval('#dev-stats .bar-row b', (els) => els.map((e) => e.textContent));
  assert(bars.length === 4 && bars.every((b) => /^\d+$/.test(b)), 'stats ' + bars);
  await shot('06-device-page');
  return `电量 ${await $text('#dev-batt')} · stats ${bars.join('/')}`;
});

await check('no PWA console errors', async () => {
  assert(!consoleErrors.length, consoleErrors.slice(0, 3).join(' | '));
  return '0';
});
await check('device did not reboot during the run', async () => {
  assert(!devlog.some((l) => /boot ok|Guru|panic|abort/.test(l)), devlog.filter((l) => /boot ok|Guru|panic|abort/.test(l)).join(' | '));
  return `${devlog.length} device log lines`;
});

// ---------------- report ----------------
const w = Math.max(...results.map((r) => r.name.length));
console.log('\n' + '─'.repeat(w + 20));
for (const r of results) console.log(`${r.ok ? 'PASS' : 'FAIL'}  ${r.name.padEnd(w)}  ${String(r.ms).padStart(6)} ms`);
const failed = results.filter((r) => !r.ok).length;
console.log('─'.repeat(w + 20));
console.log(`${results.length - failed}/${results.length} passed${failed ? `, ${failed} FAILED` : ''}   screenshots: ${SHOTS}`);
await browser.close();
mon.end(true);
await bridge.stop();
fs.rmSync(profile, { recursive: true, force: true });
process.exit(failed ? 1 : 0);
