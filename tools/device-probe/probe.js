#!/usr/bin/env node
// End-to-end probe for the real device, acting as the phone PWA
// (docs/07-companion-protocol.md). Prints a PASS/FAIL table.
//
//   node probe.js                    real broker from src/secrets.h, device on WiFi
//   node probe.js --bridge           also run bridge.js (device flashed with `pio run -e bridge`)
//   node probe.js --bridge --local   bridge + in-process local broker (no creds/WiFi needed)
//   --watch <s>   afterwards, watch device uplinks for <s> seconds (manual button tests):
//                 validates device voice WUF2, auto-sends receipt/to-pet, saves out/*.wav
//   --verbose     echo device serial log (bridge mode)
//   --no-ui       skip the injected-button UI tests (bridge build only: cmds _btn/_shot)
const fs = require('fs');
const path = require('path');
const { connect, readSecrets, startLocalBroker } = require('./common');

const argv = process.argv.slice(2);
const has = (f) => argv.includes(f);
const opt = (f, d) => (argv.includes(f) ? Number(argv[argv.indexOf(f) + 1]) : d);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const now = () => Math.floor(Date.now() / 1000);

const results = [];
function check(name, ok, detail = '') {
  results.push({ name, ok: !!ok, detail });
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${name}${detail ? '  — ' + detail : ''}`);
}

function msgId() {
  const r = Math.floor(Math.random() * 36 ** 4).toString(36).padStart(4, '0');
  return `p_${Date.now().toString(36)}_${r}`;
}

function wuf2(id, seq, total, pcm, sr = 8000) {
  const b = Buffer.alloc(36 + pcm.length * 2);
  b.write('WUF2', 0, 'latin1');
  b.writeUInt16LE(sr, 4); b[6] = 1; b[7] = 16;
  b.writeUInt16LE(seq, 8); b.writeUInt16LE(total, 10);
  b.write(id, 12, 24, 'latin1');
  for (let i = 0; i < pcm.length; i++) b.writeInt16LE(pcm[i], 36 + i * 2);
  return b;
}

function sine(ms, sr = 8000, hz = 440) {
  const n = Math.round((sr * ms) / 1000), out = new Array(n);
  for (let i = 0; i < n; i++) out[i] = Math.round(8000 * Math.sin((2 * Math.PI * hz * i) / sr));
  return out;
}

function chunks(pcm, size = 1024) {
  const c = [];
  for (let i = 0; i < pcm.length; i += size) c.push(pcm.slice(i, i + size));
  return c;
}


// RGB565 (big-endian, as M5Canvas stores it) -> PNG
function png565(buf, w, h) {
  const zlib = require('zlib');
  const raw = Buffer.alloc((w * 3 + 1) * h);
  for (let y = 0; y < h; y++) {
    raw[y * (w * 3 + 1)] = 0;
    for (let x = 0; x < w; x++) {
      const v = (buf[(y * w + x) * 2] << 8) | buf[(y * w + x) * 2 + 1];
      const o = y * (w * 3 + 1) + 1 + x * 3;
      raw[o] = ((v >> 11) & 31) * 255 / 31; raw[o + 1] = ((v >> 5) & 63) * 255 / 63; raw[o + 2] = (v & 31) * 255 / 31;
    }
  }
  const chunk = (type, data) => {
    const len = Buffer.alloc(4); len.writeUInt32BE(data.length);
    const td = Buffer.concat([Buffer.from(type), data]);
    const crc = Buffer.alloc(4); crc.writeUInt32BE(zlib.crc32(td));
    return Buffer.concat([len, td, crc]);
  };
  const ihdr = Buffer.alloc(13);
  ihdr.writeUInt32BE(w, 0); ihdr.writeUInt32BE(h, 4); ihdr[8] = 8; ihdr[9] = 2;
  return Buffer.concat([Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]), chunk('IHDR', ihdr),
                        chunk('IDAT', zlib.deflateSync(raw)), chunk('IEND', Buffer.alloc(0))]);
}

function wav(pcm, sr) {
  const h = Buffer.alloc(44);
  h.write('RIFF', 0); h.writeUInt32LE(36 + pcm.length, 4); h.write('WAVEfmt ', 8);
  h.writeUInt32LE(16, 16); h.writeUInt16LE(1, 20); h.writeUInt16LE(1, 22);
  h.writeUInt32LE(sr, 24); h.writeUInt32LE(sr * 2, 28); h.writeUInt16LE(2, 32);
  h.writeUInt16LE(16, 34); h.write('data', 36); h.writeUInt32LE(pcm.length, 40);
  return Buffer.concat([h, pcm]);
}

async function main() {
  const secrets = readSecrets();
  let broker = null, bridge = null;
  if (has('--local')) { process.env.PROBE_LOCAL = '1'; broker = await startLocalBroker(); }
  else if (secrets.placeholder) console.log('WARN: src/secrets.h still holds the example credentials; use --bridge --local');
  const devlog = [];
  if (has('--bridge')) {
    bridge = require('./bridge').start({ log: (l) => { devlog.push(l); if (has('--verbose')) console.log('  [dev] ' + l); } });
  }

  const { client, base } = connect({ clientId: 'probe-' + Math.random().toString(16).slice(2, 10), clean: true });
  const waiters = [];
  let lastStatus = null, statusTimes = [];
  client.on('message', (topic, payload, pkt) => {
    const sfx = topic.slice(base.length);
    let json = null;
    if (!sfx.startsWith('voice/')) { try { json = JSON.parse(payload.toString()); } catch { json = null; } }
    const m = { sfx, json, payload, retain: pkt.retain, t: Date.now() };
    if (sfx === 'status' && json) { lastStatus = json; if (!pkt.retain) statusTimes.push(m.t); }
    for (const w of [...waiters]) if (w.pred(m)) { waiters.splice(waiters.indexOf(w), 1); w.res(m); }
    if (onMsg) onMsg(m);
  });
  let onMsg = null;
  const waitFor = (pred, ms) => new Promise((res) => {
    const w = { pred, res };
    waiters.push(w);
    setTimeout(() => { const i = waiters.indexOf(w); if (i >= 0) { waiters.splice(i, 1); res(null); } }, ms);
  });
  const pub = (sfx, data, o = {}) => new Promise((r) =>
    client.publish(base + sfx, typeof data === 'string' || Buffer.isBuffer(data) ? data : JSON.stringify(data), { qos: 1, ...o }, r));
  const liveStatus = (pred, ms) => waitFor((m) => m.sfx === 'status' && !m.retain && m.json && pred(m.json), ms);
  const receipt = (id, st, ms) => waitFor((m) => m.sfx === 'receipt' && m.json && m.json.id === id && m.json.status === st, ms);

  await new Promise((r) => client.once('connect', r));
  await new Promise((r) => client.subscribe(base + '#', { qos: 1 }, r));
  console.log(`probe connected (${has('--local') ? 'local broker' : 'real broker'}${bridge ? ', serial bridge' : ''})\n`);

  // ---- §2 online + §5 status ----
  const online = await waitFor((m) => m.sfx === 'online' && m.payload.toString() === '1', 40000);
  check('online == "1" (retained)', online);
  const st = await liveStatus(() => true, 20000);
  check('live status heartbeat received', st);
  if (!st) return finish();
  const s = st.json;
  const types = { fw: 'string', ts: 'number', uptime: 'number', battery: 'number', charging: 'boolean',
                  rssi: 'number', anim: 'string', mode: 'string', act: 'string', unread: 'number',
                  page: 'string', asleep: 'boolean', stats: 'object', time_synced: 'boolean', last_event_seq: 'number' };
  const bad = Object.entries(types).filter(([k, t]) => typeof s[k] !== t).map(([k]) => k);
  ['food', 'mood', 'energy', 'love'].forEach((k) => { const v = s.stats && s.stats[k]; if (!(v >= 5 && v <= 100)) bad.push('stats.' + k); });
  check('status has all §5 fields with right types', !bad.length, bad.length ? 'bad: ' + bad.join(',') : `fw ${s.fw}, anim ${s.anim}, page ${s.page}`);
  check('status time_synced and ts≈now', s.time_synced && Math.abs(s.ts - now()) < 10, `ts ${s.ts}`);
  check('status retained', await new Promise((r) => {
    const c2 = connect({ clientId: 'probe-r-' + Date.now() }).client;
    c2.on('connect', () => c2.subscribe(base + 'status'));
    c2.on('message', (t, p, k) => { c2.end(true); r(k.retain); });
    setTimeout(() => { c2.end(true); r(false); }, 8000);
  }));
  const t0 = statusTimes.length;
  await sleep(15500);
  const iv = statusTimes.slice(Math.max(0, t0 - 1)).map((t, i, a) => (i ? t - a[i - 1] : 0)).slice(1);
  check('heartbeat every ~7 s', iv.some((d) => d > 5500 && d < 8500), 'intervals ms: ' + iv.join(','));

  // ---- §4 presence ----
  await pub('presence', { mode: 'sync', act: 'eat', label: '我在吃饭', since: now(), until: now() + 3600 }, { retain: true });
  let ps = await liveStatus((j) => j.mode === 'sync' && j.act === 'eat' && j.anim === 'eat', 6000);
  check('presence sync eat -> status mode/act/anim', ps, ps ? '' : JSON.stringify(lastStatus && { mode: lastStatus.mode, act: lastStatus.act, anim: lastStatus.anim }));
  await pub('presence', { mode: 'sync', act: 'dance', since: now(), until: 0 }, { retain: true });
  ps = await liveStatus((j) => j.mode === 'sync' && j.act === 'idle' && j.anim === 'sit', 6000);
  check('presence unknown act -> idle/SIT', ps);
  await pub('presence', { mode: 'sync', act: 'music', since: now(), until: now() + 6 }, { retain: true });
  ps = await liveStatus((j) => j.act === 'music' && j.anim === 'headphone', 6000);
  const exp = ps && (await liveStatus((j) => j.mode === 'free', 15000));
  check('presence until -> local expiry back to free mode', ps && exp, exp ? `after ${((exp.t - ps.t) / 1000).toFixed(1)} s` : '');
  await pub('presence', { mode: 'sync', act: 'eat', since: now(), until: now() + 3600 }, { retain: true });
  await liveStatus((j) => j.act === 'eat', 6000);

  // ---- §3 text ----
  let unread0 = lastStatus.unread;
  const tid = msgId();
  const rcpt = receipt(tid, 'delivered', 8000);
  await pub('inbox/to-pet', { id: tid, type: 'text', text: '晚上吃了啥？这是探针发的测试消息 🍜', ts: now(), show_at: 0 });
  const r1 = await rcpt;
  check('text -> receipt delivered', r1 && typeof r1.json.ts === 'number', r1 ? `${r1.t - Date.now()}` && '' : 'no receipt');
  const u1 = await liveStatus((j) => j.unread === unread0 + 1, 8000);
  check('text -> status unread +1', u1, `unread ${unread0} -> ${lastStatus.unread}`);
  unread0 = lastStatus.unread;
  const rdup = receipt(tid, 'delivered', 8000);
  await pub('inbox/to-pet', { id: tid, type: 'text', text: 'dup', ts: now(), show_at: 0 });
  const r2 = await rdup;
  await sleep(1500);
  check('duplicate id -> delivered again, not stored twice', r2 && lastStatus.unread === unread0, `unread ${lastStatus.unread}`);
  const bad1 = msgId();
  await pub('inbox/to-pet', { id: 'bad"id', type: 'text', text: 'x' });
  await pub('inbox/to-pet', '{not json');
  check('malformed inbox ignored (device still alive)', await liveStatus(() => true, 10000));

  // ---- §3.2/3.3 voice ----
  async function sendVoice(name, { order = 'normal', drop = -1, metaLast = false, ms = 1500 } = {}) {
    const id = msgId();
    const pcm = sine(ms);
    const cs = chunks(pcm);
    const meta = { id, type: 'voice', dur_ms: ms, sr: 8000, chunks: cs.length, ts: now(), show_at: 0 };
    const seqs = cs.map((_, i) => i).filter((i) => i !== drop);
    if (order === 'reverse') seqs.reverse();
    if (order === 'shuffle') seqs.sort(() => Math.random() - 0.5);
    const got = receipt(id, 'delivered', drop >= 0 ? 25000 : 15000);
    const t = Date.now();
    if (!metaLast) await pub('inbox/to-pet', meta);
    for (const i of seqs) await pub('voice/to-pet', wuf2(id, i, cs.length, cs[i]));
    if (metaLast) await pub('inbox/to-pet', meta);
    const r = await got;
    return { r, dt: Date.now() - t };
  }
  unread0 = lastStatus.unread;
  let v = await sendVoice('normal');
  check('voice (meta then 12 chunks) -> delivered', v.r, `${v.dt} ms`);
  v = await sendVoice('ooo', { order: 'shuffle', metaLast: true });
  check('voice out-of-order chunks + meta last -> delivered', v.r, `${v.dt} ms`);
  v = await sendVoice('partial', { drop: 5 });
  check('voice missing chunk -> delivered after ~10 s timeout (partial)', v.r && v.dt >= 9000, `${v.dt} ms`);
  const u2 = await liveStatus((j) => j.unread === unread0 + 3, 8000);
  check('3 voices -> unread +3', u2, `unread ${unread0} -> ${lastStatus.unread}`);

  // ---- §3.1 scheduled ----
  unread0 = lastStatus.unread;
  const sid = msgId();
  const srx = receipt(sid, 'delivered', 8000);
  const sAt = now() + 20;
  await pub('inbox/to-pet', { id: sid, type: 'text', text: '定时留言：20 秒后出现', ts: now(), show_at: sAt });
  check('scheduled msg -> delivered immediately', await srx);
  await sleep(8000);
  check('scheduled msg hidden before show_at', lastStatus.unread === unread0, `unread ${lastStatus.unread}`);
  const shown = await liveStatus((j) => j.unread === unread0 + 1, 25000);
  check('scheduled msg appears at show_at', shown && shown.t / 1000 >= sAt - 1, shown ? `at show_at${(shown.t / 1000 - sAt >= 0 ? '+' : '')}${(shown.t / 1000 - sAt).toFixed(1)} s` : 'never');

  // ---- §7 cmd ----
  const cmdAnim = async (cmd, anim, extra = {}) => {
    await pub('cmd', { cmd, ...extra });
    return liveStatus((j) => j.anim === anim, 5000);
  };
  check('cmd heart -> anim pet', await cmdAnim('heart', 'pet', { ttl: 2 }));
  check('cmd ttl elapsed -> back to presence anim (eat)', await liveStatus((j) => j.anim === 'eat', 12000));
  check('cmd celebrate -> anim happy', await cmdAnim('celebrate', 'happy', { ttl: 2 }));
  await liveStatus((j) => j.anim === 'eat', 12000);
  check('cmd poke -> anim wag', await cmdAnim('poke', 'wag', { ttl: 2 }));
  await liveStatus((j) => j.anim === 'eat', 12000);
  check('cmd miss_back -> anim pet', await cmdAnim('miss_back', 'pet', { ttl: 2 }));
  await pub('cmd', { cmd: 'volume', value: 150 });
  await pub('cmd', { cmd: 'nope' });
  check('cmd volume / unknown cmd -> device alive', await liveStatus(() => true, 10000));

  // ---- §6 log paging ----
  if (bridge && lastStatus.last_event_seq < 45) {   // bench build: ensure >2 batches
    await pub('cmd', { cmd: '_test_events', n: 45 });
    await sleep(4000);
    await liveStatus(() => true, 10000);
  }
  let last = lastStatus.last_event_seq;
  async function pull(since) {
    const batches = [];
    let done = false;
    onMsg = (m) => { if (m.sfx === 'log' && m.json) { batches.push(m.json); if (!m.json.more) done = true; } };
    await pub('log/req', { since_seq: since });
    for (let i = 0; i < 100 && !done; i++) await sleep(200);
    onMsg = null;
    return { batches, done };
  }
  let L = await pull(0);
  const evs = L.batches.flatMap((b) => b.events || []);
  const asc = evs.every((e, i) => !i || e.seq === evs[i - 1].seq + 1);
  const sizes = L.batches.map((b) => (b.events || []).length);
  const uptoOk = L.batches.every((b) => !b.events.length || b.upto === b.events[b.events.length - 1].seq);
  const moreOk = L.batches.every((b, i) => b.more === (i < L.batches.length - 1));
  check('log/req since 0 -> batches end with more:false', L.done, `${L.batches.length} batches, sizes ${sizes.join('/')}`);
  check('log batches ≤20 events, upto = last seq, more flags', sizes.every((n) => n <= 20) && uptoOk && moreOk);
  check('log seq ascending + contiguous, ends at last_event_seq', evs.length && asc && evs[evs.length - 1].seq >= last,
        `${evs.length} events, seq ${evs.length && evs[0].seq}..${evs.length && evs[evs.length - 1].seq}, status last ${last}`);
  const evOk = evs.every((e) => typeof e.ts === 'number' && typeof e.type === 'string' && typeof e.data === 'object');
  check('log events have seq/ts/type/data, include boot{fw}', evOk && evs.some((e) => e.type === 'boot' && e.data.fw));
  await liveStatus(() => true, 10000);
  check('status last_event_seq == log upto', lastStatus.last_event_seq === evs[evs.length - 1].seq,
        `status ${lastStatus.last_event_seq}, log ${evs.length && evs[evs.length - 1].seq}`);
  last = evs[evs.length - 1].seq;
  L = await pull(last - 3);
  const e3 = L.batches.flatMap((b) => b.events);
  check('log/req since last-3 -> exactly 3 newest', e3.length === 3 && e3[0].seq === last - 2 && !L.batches[L.batches.length - 1].more);
  L = await pull(last + 100);
  check('log/req beyond last -> empty, more:false', L.done && L.batches.length === 1 && !L.batches[0].events.length);

  // ---- §8 UI via injected buttons (bench build only) ----
  if (bridge && !has('--no-ui')) {
    const outDir = path.join(__dirname, 'out');
    fs.mkdirSync(outDir, { recursive: true });
    const btn = (b, ms = 120, n = 1) => pub('cmd', { cmd: '_btn', b, ms, n });
    const shot = async (name) => {
      const got = waitFor((m) => m.sfx === '_shot', 5000);
      await pub('cmd', { cmd: '_shot' });
      const m = await got;
      if (m && m.payload.length === 135 * 240 * 2) fs.writeFileSync(path.join(outDir, name + '.png'), png565(m.payload, 135, 240));
      return !!m;
    };
    const page = async (p, ms = 4000) => (lastStatus.page === p) || !!(await liveStatus((j) => j.page === p, ms));
    const ev = (type, ms) => waitFor((m) => m.sfx === 'event' && m.json && m.json.type === type, ms);
    await btn('P'); await sleep(500);
    check('screenshot PET page', await shot('1-pet'));
    // read everything: text -> read receipt; voice -> A again to play -> played receipt
    let reads = 0, plays = 0, guard = 0;
    while (lastStatus.unread > 0 && guard++ < 90) {
      const anyR = waitFor((m) => m.sfx === 'receipt' && m.json && (m.json.status === 'read' || m.json.status === 'played'), 2500);
      await btn('A');
      let r = await anyR;
      if (!r) {   // opened a voice: play it
        if (reads + plays === 0 || guard === 2) await shot('3-voice-detail');
        const pl = waitFor((m) => m.sfx === 'receipt' && m.json && m.json.status === 'played', 8000);
        const pe = ev('played', 8000);
        await btn('A');
        r = await pl;
        if (r && (await pe)) plays++;
        else break;
        await btn('B', 100, 2);   // voice detail: A only plays/stops -> back to PET, A opens next unread
        await sleep(600);
      } else if (r.json.status === 'read') { reads++; if (reads === 1) await shot('2-text-detail'); }
      await liveStatus(() => true, 8000);
    }
    check('A opens unread: text -> receipt+event read, voice A -> receipt+event played', reads > 0 && plays > 0 && lastStatus.unread === 0,
          `${reads} read, ${plays} played, unread now ${lastStatus.unread}`);
    await btn('B', 100, 2);
    check('B double in detail -> PET page', await page('pet'));
    let e = ev('pat', 4000); await btn('A');
    check('A on PET (no unread) -> event pat', await e);
    e = ev('miss_you', 4000); await btn('B', 100, 2);
    check('B double on PET -> event miss_you', await e);
    await sleep(800);
    await btn('B', 900); await sleep(1300);
    await shot('4-interact-menu');
    e = ev('feed', 4000); await btn('A');
    const fe = await e;
    check('B hold on PET -> menu, A -> event feed{item:rice}', fe && fe.json.data.item === 'rice');
    await sleep(500);
    await btn('B'); await page('inbox');
    await shot('5-inbox');
    await btn('A'); await page('detail');
    await btn('B', 900); await sleep(1300);
    await shot('6-reply-menu');
    const rep = waitFor((m) => m.sfx === 'inbox/from-pet' && m.json && m.json.type === 'text', 5000);
    e = ev('reply_sent', 5000); await btn('A');
    const rp = await rep, rs = await e;
    check('B hold in detail -> quick reply -> inbox/from-pet text + event reply_sent',
          rp && rp.json.text === '收到啦' && rs && rs.json.data.id === rp.json.id, rp ? JSON.stringify(rp.json) : '');
    if (rp) await pub('receipt/to-pet', { id: rp.json.id, status: 'read', ts: now() });
    await btn('B', 100, 2); await page('pet');
    let hops = 0;
    await btn('B'); await page('inbox');
    while (lastStatus.page !== 'status' && hops++ < 45) {   // page changes push status immediately
      await btn('B');
      if (await liveStatus((j) => j.page === 'status', 700)) break;
    }
    check('B steps through INBOX to STATUS page', lastStatus.page === 'status', `${hops} presses`);
    await shot('7-status');
    await btn('B'); check('B on STATUS -> PET', await page('pet'));
    // device recording
    const voice = { parts: {} };
    const meta = waitFor((m) => m.sfx === 'inbox/from-pet' && m.json && m.json.type === 'voice', 8000);
    onMsg = (m) => { if (m.sfx === 'voice/from-pet') { const w = m.payload; voice.parts[w.readUInt16LE(8)] = w; } };
    e = ev('voice_sent', 8000);
    await btn('A', 2600);
    await sleep(1500); await shot('8-recording');
    const vm = await meta, vs = await e;
    await sleep(3000);
    onMsg = null;
    const parts = Object.values(voice.parts);
    const okW = vm && parts.length === vm.json.chunks && parts.every((w) => w.slice(0, 4).toString() === 'WUF2' &&
      w.readUInt16LE(4) === 16000 && w[6] === 1 && w[7] === 16 && w.readUInt16LE(10) === vm.json.chunks &&
      w.slice(12, 36).toString('latin1').replace(/\0+$/, '') === vm.json.id);
    const pcmLen = parts.reduce((a, w) => a + (w.length - 36) / 2, 0);
    check('A hold 2 s -> inbox/from-pet voice meta + WUF2 16 kHz chunks + event voice_sent',
          okW && vs && Math.abs(pcmLen / 16 - vm.json.dur_ms) < 70,
          vm ? `${vm.json.dur_ms} ms, ${parts.length}/${vm.json.chunks} chunks` : 'no meta');
    if (vm) {
      const ordered = parts.sort((a, b) => a.readUInt16LE(8) - b.readUInt16LE(8)).map((w) => w.slice(36));
      const pcm = Buffer.concat(ordered);
      fs.writeFileSync(path.join(outDir, vm.json.id + '.wav'), wav(pcm, 16000));
      // content sanity: every chunk carries live mic data (not zero / not a stale or repeated buffer)
      const crypto = require('crypto');
      const hashes = ordered.map((b) => crypto.createHash('sha1').update(b).digest('hex'));
      const rms = ordered.map((b) => { let a = 0; for (let i = 0; i < b.length; i += 2) { const v = b.readInt16LE(i); a += v * v; } return Math.sqrt(a / (b.length / 2)); });
      const histFile = path.join(outDir, 'rec-hashes.json');
      let prev = [];
      try { prev = JSON.parse(fs.readFileSync(histFile, 'utf8')); } catch {}
      const zero = rms.filter((r) => r === 0).length;
      const dupSelf = hashes.length - new Set(hashes).size;
      const dupPrev = hashes.filter((h) => prev.includes(h)).length;
      fs.writeFileSync(histFile, JSON.stringify(hashes));
      check('device recording content: no all-zero / repeated / stale chunks, RMS > 0',
            !zero && !dupSelf && !dupPrev && Math.min(...rms) > 0.5,
            `rms min ${Math.min(...rms).toFixed(1)} max ${Math.max(...rms).toFixed(1)}, zero ${zero}, dup ${dupSelf}, stale ${dupPrev}`);
    }
    const none = waitFor((m) => m.sfx === 'inbox/from-pet', 4000);
    await btn('A', 900);
    check('A press <1 s total -> recording cancelled, nothing sent', !(await none));
    // 1.3 s press = 0.7 s recorded: kept (threshold is total press time)
    const short = waitFor((m) => m.sfx === 'inbox/from-pet' && m.json && m.json.type === 'voice', 6000);
    await btn('A', 1300);
    const sv = await short;
    check('A press 1.3 s total -> ~0.7 s voice sent', sv && sv.json.dur_ms > 500 && sv.json.dur_ms < 1000, sv ? `${sv.json.dur_ms} ms` : 'none');
    await sleep(2000);
    check('device alive after UI run', await liveStatus(() => true, 10000));
  }

  // ---- watch mode (manual checks) ----
  const W = opt('--watch', 0);
  if (W) {
    console.log(`\nwatching device uplinks for ${W} s — press buttons on the device now`);
    const voices = {};
    fs.mkdirSync(path.join(__dirname, 'out'), { recursive: true });
    onMsg = (m) => {
      if (m.sfx === 'event') console.log('  event', JSON.stringify(m.json));
      else if (m.sfx === 'receipt') console.log('  receipt', JSON.stringify(m.json));
      else if (m.sfx === 'inbox/from-pet') {
        console.log('  inbox/from-pet', JSON.stringify(m.json));
        if (m.json.type === 'text') pub('receipt/to-pet', { id: m.json.id, status: 'read', ts: now() });
        else voices[m.json.id] = { meta: m.json, parts: {} };
      } else if (m.sfx === 'voice/from-pet') {
        const p = m.payload, id = p.slice(12, 36).toString('latin1').replace(/\0+$/, '');
        const seq = p.readUInt16LE(8), total = p.readUInt16LE(10), sr = p.readUInt16LE(4);
        const v = (voices[id] = voices[id] || { parts: {} });
        v.parts[seq] = p.slice(36); v.total = total; v.sr = sr;
        if (Object.keys(v.parts).length === total) {
          const pcm = Buffer.concat([...Array(total).keys()].map((i) => v.parts[i]));
          const ms = Math.round((pcm.length / 2 / sr) * 1000);
          const f = path.join(__dirname, 'out', id + '.wav');
          fs.writeFileSync(f, wav(pcm, sr));
          const okMeta = v.meta && v.meta.chunks === total && Math.abs(v.meta.dur_ms - ms) < 70 && v.meta.sr === sr;
          check(`device voice ${id}: ${total} chunks @${sr} Hz, ${ms} ms, meta matches`, okMeta && sr === 16000, f);
          pub('receipt/to-pet', { id, status: 'played', ts: now() });
        }
      }
    };
    await sleep(W * 1000);
    onMsg = null;
  }

  // leave the device in free mode
  await pub('presence', { mode: 'free', since: now() }, { retain: true });
  await liveStatus((j) => j.mode === 'free', 6000);
  return finish();

  async function finish() {
    const pass = results.filter((r) => r.ok).length;
    console.log('\n================ device probe summary ================');
    for (const r of results) console.log(`${r.ok ? 'PASS' : 'FAIL'}  ${r.name}`);
    console.log(`------------------------------------------------------\n${pass}/${results.length} passed`);
    console.log('\nManual checks (need hands on the device; use --watch 120):');
    ['A short on PET (no unread) -> event pat, WAG + hearts',
     'A short with unread -> opens oldest; text -> receipt read + event read',
     'Voice detail A -> plays; at end receipt played + event played',
     'A hold >=1 s -> recording UI, release -> inbox/from-pet voice + 16 kHz WUF2 + event voice_sent',
     'A hold <1 s -> "太短了，已取消", nothing sent',
     'B double on PET -> event miss_you + "已告诉他"',
     'B long on PET -> 互动菜单 (喂饭/零食/玩球 -> feed/play events)',
     'B long in detail -> 快捷回复 -> inbox/from-pet text + reply_sent',
     'light shake -> poke; hard shake -> dizzy; face-down 5 s -> sleep, flip/key -> wake',
     'screen dims after 60 s idle (no unread); first key press only wakes',
     'new message: chime (outside 23-08), WALK 2 s, bubble; re-chime every 30 s x3'].forEach((l) => console.log('  - ' + l));
    client.end(true);
    if (bridge) await bridge.stop();
    if (broker) await broker.stop();
    process.exit(results.every((r) => r.ok) ? 0 : 1);
  }
}

main().catch((e) => { console.error(e); process.exit(2); });
