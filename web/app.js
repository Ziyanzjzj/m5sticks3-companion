// app.js — phone side of docs/07-companion-protocol.md
import { CompanionMqtt, json, text } from './mqtt-client.js';
import { AudioEngine } from './audio-engine.js';
import * as db from './db.js';
import {
  ACTS, actInfo, presenceFor, makeId, nowSec, chunkVoice, decodeWuf2, assembleVoice,
  VOICE_SR_OUT, VOICE_MAX_MS, ASSEMBLY_TIMEOUT_MS,
  eventInfo, groupEvents, weekly, weeklySummary, fmtSchedule, fmtHM, fmtAgo, fmtRemain, pad2,
  encodeCfgHash, decodeCfgHash, b64uToUint8, parseWorkerPushUrl,
} from './protocol.js';

const CFG_KEY = 'companion.config.v2';
const WP_URL_KEY = 'companion.pushWorker.v1';
const ONLINE_WINDOW_MS = 30000;   // §5
const MAX_EVENTS = 3000;
const MAX_MSGS = 1000;
const RANK = { queued: 0, sending: 1, delivered: 2, read: 3, played: 3 };
const STATUS_CN = { queued: '等待网络', sending: '发送中', delivered: '已送达', read: '已读', played: '已听' };

const $ = (id) => document.getElementById(id);
const esc = (s) => String(s).replace(/[&<>"]/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[c]));

const mqtt = new CompanionMqtt();
const audio = new AudioEngine();
const S = {
  cfg: null, who: '她', tab: 'chat',
  conn: 'disconnected', online: null, lastHb: 0, status: null, presence: null,
  msgs: new Map(), events: new Map(), lastSeq: 0, missAck: 0,
  durSel: undefined, schedAt: 0, logSyncAt: 0,
};

// ================= config =================
function loadCfg() { try { return JSON.parse(localStorage.getItem(CFG_KEY)); } catch { return null; } }

function openConfig(note) {
  const c = S.cfg || {};
  $('cfg-broker').value = c.broker || '';
  $('cfg-user').value = c.username || '';
  $('cfg-pass').value = c.password || '';
  $('cfg-pet').value = c.petId || 'puppy01';
  $('cfg-who').value = c.who || '她';
  $('config-note').hidden = !note;
  $('config-note').textContent = note || '';
  $('cfg-cancel').hidden = !S.cfg;
  $('config').showModal();
}

$('config-form').addEventListener('submit', (e) => {
  const broker = $('cfg-broker').value.trim();
  if (!/^wss?:\/\//.test(broker)) { e.preventDefault(); toast('Broker 要以 ws:// 或 wss:// 开头'); return; }
  localStorage.setItem(CFG_KEY, JSON.stringify({
    broker, username: $('cfg-user').value, password: $('cfg-pass').value,
    petId: $('cfg-pet').value.trim() || 'puppy01', who: $('cfg-who').value,
  }));
  location.reload(); // keeps ?act=… so quick-sync continues after first-time setup
});
$('cfg-cancel').addEventListener('click', () => $('config').close());
$('btn-settings').addEventListener('click', () => openConfig());
$('btn-copy-cfg').addEventListener('click', async () => {
  const broker = $('cfg-broker').value.trim();
  if (!/^wss?:\/\//.test(broker)) { toast('先填有效的 Broker 地址'); return; }
  const cfg = {
    broker, username: $('cfg-user').value, password: $('cfg-pass').value,
    petId: $('cfg-pet').value.trim() || 'puppy01', who: $('cfg-who').value,
  };
  const url = `${location.origin}${location.pathname}#cfg=${encodeCfgHash(cfg)}`;
  try {
    await navigator.clipboard.writeText(url);
    toast('已复制配置链接（含密码，注意保管）');
  } catch {
    prompt('复制下面的配置链接：', url);
  }
});

// ================= tabs =================
function showTab(tab) {
  S.tab = tab;
  document.querySelectorAll('.tab').forEach((b) => b.classList.toggle('on', b.dataset.tab === tab));
  document.querySelectorAll('.page').forEach((p) => { p.hidden = p.dataset.page !== tab; });
  document.body.dataset.tab = tab;
  if (tab === 'chat') { markTextsRead(); scrollChat(); }
  if (tab === 'log') { $('badge-log').hidden = true; renderLog(); }
}
document.querySelectorAll('.tab').forEach((b) => b.addEventListener('click', () => showTab(b.dataset.tab)));

let toastTimer;
function toast(msg) {
  const t = $('toast');
  t.textContent = msg;
  t.hidden = false;
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => { t.hidden = true; }, 2200);
}

function setAv(el, anim) {
  el.className = el.className.replace(/\bav-(?!mini|big)[a-z]+/g, '').trim() + ' av-' + (anim || 'idle');
}

// ================= outbox (persisted, flushed on connect) =================
const waiters = new Map(); // outbox key -> resolve
let flushing = false, flushAgain = false;

async function enqueue(items) {
  const keys = [];
  for (const it of items) keys.push(await db.put('outbox', it));
  flush();
  return Promise.all(keys.map((k) => new Promise((r) => waiters.set(k, r))));
}

async function flush() {
  if (flushing) { flushAgain = true; return; }
  if (!mqtt.connected) return;
  flushing = true;
  do {
    flushAgain = false;
    const list = await db.entries('outbox');
    // Pipelined QoS1 publishes; mqtt.js keeps order. Failed ones stay for the next connect.
    await Promise.allSettled(list.map(([k, it]) => mqtt.publish(it.suffix, it.payload, { retain: !!it.retain }).then(async () => {
      await db.del('outbox', k);
      if (it.metaOf) setMsgStatus(it.metaOf, 'sending');
      const w = waiters.get(k);
      if (w) { waiters.delete(k); w(); }
    })));
  } while (flushAgain && mqtt.connected);
  flushing = false;
  refreshQueuedLabels();
}

// ================= connection & online =================
mqtt.addEventListener('conn', (e) => {
  S.conn = e.detail;
  document.body.dataset.conn = S.conn;
  const dot = $('conn-dot');
  dot.className = 'conn-dot ' + S.conn;
  dot.title = { connecting: '连接中…', connected: '已连接服务器', disconnected: '未连接', error: '连接出错' }[S.conn];
  if (S.conn === 'connected') { flush(); requestLog(); requestInbox(); }
  refreshQueuedLabels();
  renderOnline();
});

const isOnline = () => S.online === '1' && Date.now() - S.lastHb < ONLINE_WINDOW_MS && S.conn === 'connected';

function renderOnline() {
  const on = isOnline();
  document.body.dataset.online = on ? '1' : '0';
  for (const id of ['peer-pill', 'dev-online']) {
    const el = $(id);
    el.className = 'pill ' + (on ? 'pill-on' : 'pill-off');
    el.querySelector('span').textContent = S.conn !== 'connected' && id === 'peer-pill'
      ? (S.conn === 'connecting' ? '连接服务器中…' : '未连接服务器')
      : on ? (id === 'peer-pill' ? '设备在线' : '在线') : (id === 'peer-pill' ? '设备离线' : '离线');
  }
  $('dev-hb').textContent = S.lastHb ? `心跳 ${fmtAgo(S.lastHb / 1000)}` : '还没收到心跳';
}
setInterval(() => { renderOnline(); renderPresence(); renderDeviceLast(); }, 1000);

// ================= incoming =================
mqtt.addEventListener('message', (e) => {
  const { suffix, payload, retained } = e.detail;
  switch (suffix) {
    case 'online': {
      const prev = S.online;
      S.online = text(payload).trim();
      renderOnline();
      if (S.online === '1' && prev !== '1') {
        requestInbox();
        resendUndelivered();
      }
      break;
    }
    case 'status': onStatus(json(payload), retained); break;
    case 'presence': S.presence = payload.length ? json(payload) : null; renderPresence(); break;
    case 'inbox/from-pet': onInbox(json(payload), false); break;
    case 'voice/from-pet': onVoiceChunk(payload, false); break;
    case 'receipt': onReceipt(json(payload)); break;
    case 'event': onEvent(json(payload)); break;
    case 'log': onLog(json(payload)); break;
    default:
      if (suffix.startsWith('mb/from/')) onMailboxFrom(suffix, payload);
      break;
  }
});

function clearMailboxFrom(id, chunks = 0) {
  if (!mqtt.connected || !id) return;
  mqtt.publish(`mb/from/${id}`, '', { retain: true }).catch(() => {});
  for (let i = 0; i < chunks; i++) {
    mqtt.publish(`mb/from/${id}/${i}`, '', { retain: true }).catch(() => {});
  }
}

function onMailboxFrom(suffix, payload) {
  if (!payload || payload.length === 0) return; // empty retained clear echo
  if (suffix === 'mb/from/_miss') {
    const d = json(payload);
    if (d && (!d.ts || nowSec() - d.ts < 86400)) {
      showMiss({ seq: d.seq || 0, ts: d.ts || nowSec(), fromMailbox: true });
    }
    return;
  }
  if (suffix.startsWith('mb/from/_rcpt/')) {
    const r = json(payload);
    if (r) onReceipt(r);
    mqtt.publish(suffix, '', { retain: true }).catch(() => {});
    return;
  }
  const rest = suffix.slice('mb/from/'.length);
  if (!rest.includes('/')) onInbox(json(payload), true);
  else onVoiceChunk(payload, true);
}

function onStatus(d, retained) {
  if (!d) return;
  const wasOn = isOnline();
  S.status = d;
  // A retained status is a stale snapshot: only its own ts counts as a heartbeat.
  S.lastHb = retained ? (d.ts ? Math.min(Date.now(), d.ts * 1000) : 0) : Date.now();
  renderOnline();
  renderDevice();
  if (!retained && !wasOn && isOnline()) resendUndelivered();
  if (!Number.isInteger(d.last_event_seq)) return;
  if (d.last_event_seq < S.lastSeq) resetEvents(); // device log was wiped / seq restarted
  else if (d.last_event_seq > S.lastSeq) requestLog();
}

async function resetEvents() {
  S.events.clear();
  S.lastSeq = 0;
  S.missAck = 0;
  await db.clear('events');
  await db.put('kv', 0, 'lastSeq');
  await db.put('kv', 0, 'missAck');
  clearTimeout(logStall);
  logStall = 0;
  renderLog();
  requestLog();
}

// ================= chat =================
let lastMsgAt = 0;
let inboxReqAt = 0;
let lastResendCheckAt = 0;
const retryAtMap = new Map();
function requestInbox(force = false) {
  if (!mqtt.connected) return;
  const now = Date.now();
  if (!force && now - inboxReqAt < 4000) return;
  inboxReqAt = now;
  mqtt.publish('inbox/req', {}).catch(() => {});
}

function buildOutboxItems(m) {
  const useMb = S.status?.mb === true;
  if (m.type === 'text') {
    const payload = JSON.stringify({ id: m.id, type: 'text', text: m.text, ts: m.ts, show_at: m.show_at || 0 });
    const out = [{ suffix: `mb/to/${m.id}`, payload, retain: true, metaOf: m.id }];
    // Backward compat with v2.2.0 devices that don't yet subscribe to mb/to/#
    if (!useMb) out.push({ suffix: 'inbox/to-pet', payload, retain: false });
    return out;
  }
  if (m.type === 'voice' && m.pcm) {
    const sr = m.sr || VOICE_SR_OUT;
    const frames = chunkVoice(m.id, new Int16Array(m.pcm), sr);
    const meta = JSON.stringify({ id: m.id, type: 'voice', dur_ms: m.dur_ms, sr, chunks: frames.length, ts: m.ts, show_at: m.show_at || 0 });
    if (useMb) {
      return [
        { suffix: `mb/to/${m.id}`, payload: meta, retain: true, metaOf: m.id },
        ...frames.map((f, i) => ({ suffix: `mb/to/${m.id}/${i}`, payload: f, retain: true })),
      ];
    }
    return [
      { suffix: 'inbox/to-pet', payload: meta, retain: false, metaOf: m.id },
      ...frames.map((f) => ({ suffix: 'voice/to-pet', payload: f, retain: false })),
    ];
  }
  return [];
}

function resendMsg(id, manual = false) {
  const m = S.msgs.get(id);
  if (!m || m.dir !== 'out' || RANK[m.status] >= RANK.delivered) return false;
  const items = buildOutboxItems(m);
  if (!items.length) return false;
  retryAtMap.set(id, Date.now());
  enqueue(items);
  if (manual) toast(mqtt.connected ? '正在补发给设备…' : '已加入待发队列，连网后自动发送');
  return true;
}

// When the device comes online after >2h offline (EMQX Serverless session expiry),
// automatically re-deliver recent outgoing messages that never got a "delivered" receipt.
// Device deduplicates strictly by message id (src/inbox.cpp).
function resendUndelivered() {
  if (!mqtt.connected || !isOnline()) return;
  const now = Date.now();
  if (now - lastResendCheckAt < 20000) return;
  lastResendCheckAt = now;
  const maxAgeMs = 7 * 24 * 3600 * 1000;
  const pending = [...S.msgs.values()]
    .filter((m) => m.dir === 'out' && m.status === 'sending' &&
      now - (m.at || m.ts * 1000) >= 8000 &&
      now - (m.at || m.ts * 1000) <= maxAgeMs &&
      now - (retryAtMap.get(m.id) || 0) >= 30000)
    .sort((a, b) => (a.at || 0) - (b.at || 0))
    .slice(-10);
  if (!pending.length) return;
  for (const m of pending) resendMsg(m.id, false);
  toast(`设备已上线，正在自动补发 ${pending.length} 条未送达消息…`);
}

async function saveMsg(m) {
  m.at = m.at || S.msgs.get(m.id)?.at || (lastMsgAt = Math.max(Date.now(), lastMsgAt + 1)); // chat order = local arrival order
  S.msgs.set(m.id, m);
  await db.put('msgs', m);
  renderMsg(m);
  updateBadges();
}

function setMsgStatus(id, status) {
  const m = S.msgs.get(id);
  if (!m || m.dir !== 'out' || RANK[status] <= RANK[m.status]) return;
  m.status = status;
  saveMsg(m);
}

function onReceipt(r) {
  if (r && r.id && RANK[r.status] !== undefined) setMsgStatus(r.id, r.status);
}

function onInbox(m, fromMb = false) {
  if (!m || !m.id) return;
  if (m.type === 'text') {
    const prev = S.msgs.get(m.id);
    if (prev) {
      if (fromMb) clearMailboxFrom(m.id, 0);
      if (!prev.unread) enqueue([{ suffix: 'receipt/to-pet', payload: JSON.stringify({ id: m.id, status: 'read', ts: nowSec() }) }]);
      return;
    }
    saveMsg({ id: m.id, dir: 'in', type: 'text', text: String(m.text || '').slice(0, 200), ts: m.ts || nowSec(), unread: true })
      .then(() => { if (fromMb) clearMailboxFrom(m.id, 0); });
    notifyIncoming();
  } else if (m.type === 'voice') {
    if (voiceDone(m.id)) {
      if (fromMb) clearMailboxFrom(m.id, m.chunks || 0);
      const prev = S.msgs.get(m.id);
      if (prev && !prev.unread) enqueue([{ suffix: 'receipt/to-pet', payload: JSON.stringify({ id: m.id, status: 'played', ts: nowSec() }) }]);
      return;
    }
    const a = asmPiece(m.id);
    a.meta = m;
    if (fromMb) a.fromMb = true;
    asmCheck(m.id);
  }
}

// --- device voice assembly (§3.2: any order, 10 s timeout, missing chunks = silence) ---
const asm = new Map();
// a clip already stored complete is final: late duplicates must not overwrite it
const voiceDone = (id) => { const m = S.msgs.get(id); return !!(m && m.type === 'voice' && !m.partial); };

function asmPiece(id) {
  let a = asm.get(id);
  if (!a) { a = { meta: null, chunks: new Map(), total: 0, sr: 0, recv: nowSec(), timer: 0, done: false }; asm.set(id, a); }
  clearTimeout(a.timer);
  a.timer = setTimeout(() => asmFinish(id), ASSEMBLY_TIMEOUT_MS);
  return a;
}

function onVoiceChunk(buf, fromMb = false) {
  const f = decodeWuf2(buf);
  if (!f || !f.id || f.bits !== 16 || f.ch !== 1) return;
  if (voiceDone(f.id)) {
    if (fromMb) clearMailboxFrom(f.id, f.total);
    return;
  }
  const a = asmPiece(f.id);
  if (fromMb) a.fromMb = true;
  a.chunks.set(f.seq, f.pcm);
  a.total = Math.max(a.total, f.total);
  a.sr = f.sr;
  asmCheck(f.id);
}

function asmCheck(id) {
  const a = asm.get(id);
  const total = a.meta?.chunks || a.total;
  if (a.meta && total && a.chunks.size >= total) asmFinish(id);
}

async function asmFinish(id) {
  const a = asm.get(id);
  if (!a) return;
  clearTimeout(a.timer);
  if (voiceDone(id)) { asm.delete(id); return; }
  const total = a.meta?.chunks || a.total;
  const sr = a.meta?.sr || a.sr || 16000;
  if (!total) { asm.delete(id); return; }
  const expect = a.meta?.dur_ms ? Math.round((a.meta.dur_ms * sr) / 1000) : 0;
  const { pcm, partial } = assembleVoice(a.chunks, total, expect);
  const prev = S.msgs.get(id);
  await saveMsg({
    id, dir: 'in', type: 'voice', sr, pcm: pcm.buffer,
    dur_ms: a.meta?.dur_ms || Math.round((pcm.length / sr) * 1000),
    ts: a.meta?.ts || prev?.ts || a.recv, partial,
    unread: prev ? prev.unread : true, receipted: prev?.receipted,
  });
  if (!prev) notifyIncoming();
  if (a.fromMb) clearMailboxFrom(id, total);
  // If chunks were dropped in transit, request a single automatic backfill to patch the clip
  if (partial && !retriedPartial.has(id)) {
    retriedPartial.add(id);
    setTimeout(() => requestInbox(true), 1200);
  }
  // keep the buffer a minute so late chunks/meta can still patch a partial clip
  if (!a.done) { a.done = true; setTimeout(() => asm.delete(id), 60000); }
}
const retriedPartial = new Set();

function notifyIncoming() {
  if (navigator.vibrate) navigator.vibrate(60);
  if (S.tab === 'chat') markTextsRead();
}

// auto receipt/to-pet "read" for device texts while the chat is on screen
function markTextsRead() {
  if (S.tab !== 'chat' || document.visibilityState !== 'visible') return;
  for (const m of S.msgs.values()) {
    if (m.dir === 'in' && m.type === 'text' && m.unread) sendMyReceipt(m, 'read');
  }
}
let hiddenAt = 0;
document.addEventListener('visibilitychange', () => {
  if (document.visibilityState === 'hidden') {
    hiddenAt = Date.now();
    return;
  }
  markTextsRead();
  // On iOS, backgrounding kills the WebSocket silently; force instant reconnect instead of waiting 30 s keepalive
  if (hiddenAt && Date.now() - hiddenAt > 10000 && S.cfg) {
    hiddenAt = 0;
    mqtt.reconnectNow();
  } else {
    requestInbox();
  }
});

function sendMyReceipt(m, status) {
  m.unread = false;
  saveMsg(m);
  if (m.receipted) return;
  m.receipted = true;
  enqueue([{ suffix: 'receipt/to-pet', payload: JSON.stringify({ id: m.id, status, ts: nowSec() }) }]);
}

function updateBadges() {
  const n = [...S.msgs.values()].filter((m) => m.dir === 'in' && m.unread).length;
  const b = $('badge-chat');
  b.hidden = !n;
  b.textContent = n;
}

// --- sending ---
async function sendText(t) {
  const m = { id: makeId('p'), dir: 'out', type: 'text', text: t, ts: nowSec(), show_at: S.schedAt, status: 'queued' };
  await saveMsg(m);
  scrollChat(true);
  enqueue(buildOutboxItems(m));
  clearSchedule();
}

async function sendVoice(pcm, durMs) {
  const id = makeId('p');
  const m = { id, dir: 'out', type: 'voice', sr: VOICE_SR_OUT, pcm: pcm.buffer, dur_ms: durMs, ts: nowSec(), show_at: S.schedAt, status: 'queued' };
  await saveMsg(m);
  scrollChat(true);
  enqueue(buildOutboxItems(m));
  clearSchedule();
}

$('chat-form').addEventListener('submit', (e) => {
  e.preventDefault();
  const t = $('chat-input').value.trim();
  if (!t) return;
  $('chat-input').value = '';
  sendText(t);
});

// --- schedule ---
function localInputValue(d) {
  return `${d.getFullYear()}-${pad2(d.getMonth() + 1)}-${pad2(d.getDate())}T${pad2(d.getHours())}:${pad2(d.getMinutes())}`;
}
$('btn-sched').addEventListener('click', () => {
  const row = $('sched-row');
  if (!row.hidden) { clearSchedule(); return; }
  const d = new Date(); d.setDate(d.getDate() + 1); d.setHours(8, 0, 0, 0);
  const inp = $('sched-input');
  inp.min = localInputValue(new Date());
  inp.value = localInputValue(d);
  row.hidden = false;
  onSchedChange();
});
function onSchedChange() {
  const v = $('sched-input').value;
  const t = v ? Math.floor(new Date(v) / 1000) : 0;
  S.schedAt = t > nowSec() ? t : 0;
  $('btn-sched').classList.toggle('on', !!S.schedAt);
  $('sched-row').querySelector('span').textContent = S.schedAt ? '⏰ ' + fmtSchedule(S.schedAt).replace('定时 · ', '') + ' 送达' : '⏰ 选个将来的时间';
}
$('sched-input').addEventListener('input', onSchedChange);
$('sched-input').addEventListener('change', onSchedChange);
$('sched-clear').addEventListener('click', clearSchedule);
function clearSchedule() {
  S.schedAt = 0;
  $('sched-row').hidden = true;
  $('btn-sched').classList.remove('on');
}

// --- voice mode / hold to record ---
let voiceMode = false;
$('btn-mode').addEventListener('click', () => {
  voiceMode = !voiceMode;
  $('btn-mode').textContent = voiceMode ? '⌨' : '🎤';
  $('chat-input').hidden = voiceMode;
  $('btn-send').hidden = voiceMode;
  $('btn-hold').hidden = !voiceMode;
});

(function bindHold() {
  const btn = $('btn-hold');
  let t0 = 0, y0 = 0, cancel = false, tick = 0, active = false;
  const ov = $('rec-overlay');
  const finish = (send) => {
    if (!active) return;
    active = false;
    clearInterval(tick);
    ov.hidden = true;
    btn.classList.remove('active');
    btn.textContent = '按住 说话';
    const r = audio.stopRecording(VOICE_SR_OUT);
    if (!r || !send) return;
    if (r.durMs < 1000) { toast('说话时间太短'); return; }
    const max = (VOICE_MAX_MS / 1000) * VOICE_SR_OUT;
    const pcm = r.pcm.length > max ? r.pcm.slice(0, max) : r.pcm;
    sendVoice(pcm, Math.round((pcm.length / VOICE_SR_OUT) * 1000));
  };
  btn.addEventListener('pointerdown', async (e) => {
    e.preventDefault();
    if (active) return;
    try { btn.setPointerCapture(e.pointerId); } catch {}
    active = true; cancel = false; y0 = e.clientY; t0 = Date.now();
    btn.classList.add('active');
    btn.textContent = '松开 发送';
    ov.hidden = false;
    ov.classList.remove('cancel');
    $('rec-time').textContent = '0″';
    $('rec-hint').textContent = '松开发送 · 上滑取消';
    try {
      await audio.startRecording();
    } catch (err) {
      active = false; ov.hidden = true; btn.classList.remove('active'); btn.textContent = '按住 说话';
      toast('无法使用麦克风：' + (err.message || err));
      return;
    }
    if (!active) { audio.cancelRecording(); return; } // released while mic was starting
    tick = setInterval(() => {
      const s = (Date.now() - t0) / 1000;
      $('rec-time').textContent = Math.floor(s) + '″';
      $('rec-level').style.width = Math.min(100, audio.level * 160) + '%';
      if (s * 1000 >= VOICE_MAX_MS) finish(true); // §3.1: ≤ 20 s, auto-send
    }, 100);
  });
  btn.addEventListener('pointermove', (e) => {
    if (!active) return;
    cancel = y0 - e.clientY > 70;
    ov.classList.toggle('cancel', cancel);
    $('rec-hint').textContent = cancel ? '松开手指，取消发送' : '松开发送 · 上滑取消';
  });
  btn.addEventListener('pointerup', () => finish(!cancel));
  btn.addEventListener('pointercancel', () => finish(false));
  btn.addEventListener('contextmenu', (e) => e.preventDefault());
})();

// --- rendering ---
const els = new Map();
function scrollChat(force) {
  const list = $('chat-list');
  if (force || list.scrollHeight - list.scrollTop - list.clientHeight < 160) list.scrollTop = list.scrollHeight;
}

function statusText(m) {
  if (m.dir !== 'out') return '';
  if (m.status === 'queued') return S.conn === 'connected' ? '发送中' : '等待网络';
  return STATUS_CN[m.status] || '';
}

function renderMsg(m) {
  const list = $('chat-list');
  $('chat-empty').hidden = true;
  let el = els.get(m.id);
  const nearBottom = list.scrollHeight - list.scrollTop - list.clientHeight < 160;
  if (!el) {
    el = document.createElement('div');
    el.dataset.id = m.id;
    el.dataset.at = m.at;
    els.set(m.id, el);
    let before = null;
    for (const c of list.querySelectorAll('.msg')) if (+c.dataset.at > m.at) { before = c; break; }
    list.insertBefore(el, before);
  }
  el.className = `msg ${m.dir} ${m.type}` + (m.unread ? ' unread' : '');
  el.dataset.status = m.status || '';
  let body;
  if (m.type === 'voice') {
    const sec = Math.max(1, Math.round(m.dur_ms / 1000));
    const w = Math.min(100, 30 + sec * 3.5);
    body = `<button class="bubble voice-bubble" style="width:${w}%"><span class="vicon">${m.dir === 'out' ? '' : '▶'}</span><span class="wave"><i></i><i></i><i></i><i></i></span><span class="vdur">${sec}″</span><span class="vicon">${m.dir === 'out' ? '◀' : ''}</span></button>`;
  } else {
    body = `<div class="bubble">${esc(m.text)}</div>`;
  }
  const meta = [fmtHM(m.ts)];
  if (m.show_at) meta.push(`<span class="sched">${fmtSchedule(m.show_at)}</span>`);
  if (m.partial) meta.push('部分丢失');
  const st = statusText(m);
  if (st) meta.push(`<span class="st st-${m.status}">${st}</span>`);
  if (m.dir === 'out' && m.status === 'sending') meta.push('<button type="button" class="retry-btn">重发</button>');
  el.innerHTML = (m.dir === 'in' ? '<div class="av av-idle av-face"></div>' : '') +
    `<div class="msg-col">${body}<div class="meta">${meta.join(' · ')}</div></div>`;
  if (m.type === 'voice') el.querySelector('.bubble').addEventListener('click', () => playMsg(m.id));
  el.querySelector('.retry-btn')?.addEventListener('click', () => resendMsg(m.id, true));
  if (nearBottom) scrollChat(true);
}

function refreshQueuedLabels() {
  for (const m of S.msgs.values()) if (m.dir === 'out' && m.status === 'queued') renderMsg(m);
}

let playingId = null;
async function playMsg(id) {
  const m = S.msgs.get(id);
  if (!m || !m.pcm) return;
  if (playingId === id) { audio.stop(); return; }
  // Start playback synchronously inside the click gesture (before any await) for iOS Safari!
  const playPromise = audio.play(new Int16Array(m.pcm), m.sr);
  if (m.dir === 'in' && m.unread && !m.partial) sendMyReceipt(m, 'played');
  playingId = id;
  els.get(id)?.classList.add('playing');
  try {
    const res = await playPromise;
    if (res?.silent) toast(m.partial ? '这条语音丢包较严重，几乎没有声音' : '这条语音录到的声音极小或为空白');
  } catch (e) {
    toast('播放失败：' + (e.message || e));
  }
  els.get(id)?.classList.remove('playing');
  if (playingId === id) playingId = null;
}

// ================= presence =================
function renderActs() {
  $('act-grid').innerHTML = ACTS.map((a) => a.featured
    ? `<button class="act act-featured" data-act="${a.act}"><span class="av av-${a.anim}"></span><span class="act-f-txt"><b>${a.emoji} ${a.label}</b><small>${a.sub || ''}</small></span></button>`
    : `<button class="act" data-act="${a.act}"><span class="av av-${a.anim}"></span><b>${a.emoji} ${a.label}</b></button>`).join('');
  $('act-grid').addEventListener('click', (e) => {
    const b = e.target.closest('.act');
    if (b) setPresence(presenceFor(b.dataset.act, S.durSel));
  });
}

$('dur-chips').addEventListener('click', (e) => {
  const c = e.target.closest('.chip');
  if (!c) return;
  document.querySelectorAll('#dur-chips .chip').forEach((x) => x.classList.toggle('on', x === c));
  S.durSel = c.dataset.dur === '' ? undefined : +c.dataset.dur;
});
$('btn-free').addEventListener('click', () => setPresence(presenceFor('free')));
$('btn-free-now').addEventListener('click', () => setPresence(presenceFor('free')));

async function setPresence(p) {
  S.presence = p;
  renderPresence();
  // only the newest presence matters: drop queued older ones
  for (const [k, it] of await db.entries('outbox')) if (it.suffix === 'presence') await db.del('outbox', k);
  if (!mqtt.connected) toast('暂时没连上，连上后自动同步');
  const done = enqueue([{ suffix: 'presence', payload: JSON.stringify(p), retain: true }]);
  done.then(() => toast(p.mode === 'free' ? '已切回自由模式' : `已同步：${p.label}`));
  return done;
}

function presenceExpired(p) { return p && p.mode === 'sync' && p.until && p.until <= nowSec(); }

function renderPresence() {
  const p = S.presence;
  const sync = p && p.mode === 'sync' && !presenceExpired(p);
  setAv($('now-av'), sync ? actInfo(p.act).anim : 'idle');
  $('now-label').textContent = sync ? (p.label || actInfo(p.act).label) : '自由模式';
  $('now-remain').textContent = sync ? (p.until ? `还剩 ${fmtRemain(p.until)}` : '手动结束前一直保持') : '分身在自己生活';
  $('btn-free-now').hidden = !sync;
  document.querySelectorAll('.act').forEach((b) => b.classList.toggle('on', !!sync && b.dataset.act === p.act));
}

// ================= device =================
const ANIM_CN = {
  idle: '发呆', walk: '散步', happy: '开心', sad: '难过', sleep: '睡觉', angry: '生气', eat: '吃饭',
  wag: '摇尾巴', sit: '坐着', headphone: '听歌', coding: '敲代码', pet: '想你',
  work: '上班', game: '打游戏', tired: '好累呀', movie: '看剧', workout: '运动', drink: '喝奶茶', hug: '抱抱',
  drive: '开车', hungry: '饿啦', xmas: '过圣诞 🎄',
};
const STAT_CN = [['food', '饱食', '🍚'], ['mood', '心情', '😊'], ['energy', '精力', '⚡'], ['love', '亲密', '💗']];

function renderDevice() {
  const d = S.status;
  if (!d) return;
  const anim = String(d.anim || 'idle').toLowerCase();
  setAv($('dev-av'), ANIM_CN[anim] ? anim : 'idle');
  $('dev-anim').textContent = `正在${ANIM_CN[anim] || anim}` + (d.asleep ? ' · 屏幕已休眠' : '');
  $('dev-batt').textContent = d.battery != null ? `${d.charging ? '⚡' : ''}${d.battery}%` : '--';
  $('dev-batt').closest('.tile')?.classList.toggle('tile-warn', d.battery != null && d.battery <= 15 && !d.charging);
  $('dev-rssi').textContent = d.rssi != null ? `${d.rssi > -60 ? '强' : d.rssi > -75 ? '中' : '弱'} ${d.rssi}` : '--';
  $('dev-unread').textContent = d.unread ?? '--';
  const st = d.stats || {};
  $('dev-stats').innerHTML = STAT_CN.map(([k, cn, em]) => {
    const n = Number(st[k]);
    const ok = Number.isFinite(n);
    const v = ok ? Math.max(0, Math.min(100, Math.round(n))) : 0;
    return `<div class="bar-row"><span>${em} ${cn}</span><div class="bar"><i class="bar-${k}" style="width:${v}%"></i></div><b>${ok ? v : '--'}</b></div>`;
  }).join('');
  const up = d.uptime ? `${Math.floor(d.uptime / 3600)} 小时 ${Math.floor((d.uptime % 3600) / 60)} 分` : '--';
  $('dev-meta').textContent = `固件 ${d.fw || '?'} · 已运行 ${up} · ${d.time_synced ? '已校时' : '未校时'}`;
  if (typeof d.push === 'boolean') $('push-state').textContent = d.push ? '（已开启）' : '（未配置）';
  if (typeof d.theme === 'string') renderXmasSkin(d.theme === 'xmas');
}

let xmasSkinOn = true;
function renderXmasSkin(on) {
  xmasSkinOn = !!on;
  const b = $('btn-xmas-skin');
  if (!b) return;
  b.textContent = xmasSkinOn ? '已开启 ❄️' : '已关闭';
  b.className = 'btn btn-sm ' + (xmasSkinOn ? 'btn-primary' : 'btn-ghost');
}
$('btn-xmas-skin')?.addEventListener('click', () => {
  const next = !xmasSkinOn;
  renderXmasSkin(next);
  sendCmd({ cmd: 'theme', value: next ? 'xmas' : 'default' }, next ? '🎅 已开启全局圣诞皮肤' : '已切换回日常皮肤');
});

const INTERACT = new Set(['pat', 'feed', 'play', 'poke', 'dizzy', 'miss_you', 'read', 'played', 'voice_sent', 'reply_sent', 'wake', 'sleep']);
function renderDeviceLast() {
  let last = 0;
  for (const e of S.events.values()) if (INTERACT.has(e.type) && e.ts > last) last = e.ts;
  $('dev-last').textContent = last ? fmtAgo(last) : '--';
}

async function sendCmd(obj, okMsg) {
  try {
    await mqtt.publish('cmd', obj);
    if (okMsg) toast(okMsg);
    return true;
  } catch {
    toast('还没连上，稍后再试');
    return false;
  }
}
document.querySelectorAll('[data-cmd]').forEach((b) => b.addEventListener('click', () => {
  const msg = { poke: `你拍了拍${S.who}`, heart: '比心已送达 💗', celebrate: '撒花 🎉' }[b.dataset.cmd];
  sendCmd({ cmd: b.dataset.cmd }, msg);
}));
$('dev-vol').addEventListener('change', (e) => sendCmd({ cmd: 'volume', value: +e.target.value }, `音量 ${e.target.value}`));
$('btn-push-save').addEventListener('click', () => {
  const token = $('push-token').value.trim();
  const url = `${location.origin}${location.pathname}`;
  sendCmd(
    { cmd: 'push_cfg', token, url, test: !!token },
    token ? '已保存，正在发送测试提醒…' : '已关闭设备离线提醒',
  );
  if (token) $('push-token').value = '';
});

// --- Native Home Screen PWA Web Push (Cloudflare Worker + APNs/FCM) ---
async function refreshWebPushUi() {
  const saved = localStorage.getItem(WP_URL_KEY) || '';
  if (saved && !$('wp-url').value) $('wp-url').value = saved;
  if (!('serviceWorker' in navigator) || !('PushManager' in window)) {
    $('wp-state').textContent = '需先添加到主屏幕';
    $('btn-wp-disable').hidden = true;
    return;
  }
  try {
    const reg = await navigator.serviceWorker.ready;
    const sub = await reg.pushManager.getSubscription();
    $('wp-state').textContent = sub ? '本机已开启 ✅' : '未开启';
    $('btn-wp-disable').hidden = !sub;
  } catch {
    $('wp-state').textContent = '未开启';
  }
}

function setWpLog(msg) {
  const el = $('wp-log');
  el.hidden = !msg;
  el.textContent = msg || '';
}

function fetchTimeout(url, opts = {}, ms = 8000) {
  const ac = new AbortController();
  const t = setTimeout(() => ac.abort(), ms);
  return fetch(url, { ...opts, signal: ac.signal }).finally(() => clearTimeout(t));
}

$('btn-wp-enable').addEventListener('click', async () => {
  if (!('serviceWorker' in navigator) || !('PushManager' in window) || !('Notification' in window)) {
    const m = '当前浏览器不支持推送：请先在 Safari 点底部分享 →「添加到主屏幕」，再从桌面小分身图标打开！';
    setWpLog(m); toast(m);
    return;
  }
  const info = parseWorkerPushUrl($('wp-url').value.trim(), S.cfg?.petId || 'puppy01');
  if (!info) {
    const m = '地址格式不对：请粘贴完整链接（含 /push/puppy01?secret=...）';
    setWpLog(m); toast(m);
    return;
  }
  const btn = $('btn-wp-enable');
  btn.disabled = true;
  try {
    setWpLog('1/4 正在请求通知权限…');
    const perm = await Notification.requestPermission();
    if (perm !== 'granted') {
      const m = '未允许通知权限（当前：' + perm + '），请在 iPhone 设置 → 小分身 里打开通知';
      setWpLog(m); toast(m);
      return;
    }
    setWpLog('2/4 正在连接 Worker 获取公钥…');
    let keyRes;
    try {
      keyRes = await fetchTimeout(`${info.base}/vapid-public-key`, {}, 8000);
    } catch {
      throw new Error('连不上 Worker（国内直连 *.workers.dev 常被墙，请开代理或给 Worker 绑定自定义域名）');
    }
    if (!keyRes.ok) throw new Error('获取公钥失败 (HTTP ' + keyRes.status + ')');
    const { publicKey } = await keyRes.json();
    if (!publicKey) throw new Error('Worker 尚未配置 VAPID_PUBLIC_KEY');

    setWpLog('3/4 正在向系统注册本机推送…');
    const reg = await Promise.race([
      navigator.serviceWorker.ready,
      new Promise((_, rej) => setTimeout(() => rej(new Error('Service Worker 未就绪，请完全关闭重开一次')), 8000)),
    ]);
    let sub = await reg.pushManager.getSubscription();
    const appKey = b64uToUint8(publicKey);
    if (sub) {
      const prevKey = sub.options?.applicationServerKey ? new Uint8Array(sub.options.applicationServerKey) : null;
      const same = prevKey && prevKey.length === appKey.length && prevKey.every((b, i) => b === appKey[i]);
      if (!same) { await sub.unsubscribe(); sub = null; }
    }
    if (!sub) sub = await reg.pushManager.subscribe({ userVisibleOnly: true, applicationServerKey: appKey });

    setWpLog('4/4 正在保存订阅并通知设备发测试…');
    const subRes = await fetchTimeout(`${info.base}/subscribe?secret=${encodeURIComponent(info.secret)}`, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ petId: info.petId, subscription: sub.toJSON() }),
    }, 8000);
    if (subRes.status === 403) throw new Error('secret 密钥不匹配');
    if (!subRes.ok) throw new Error('订阅保存失败 (HTTP ' + subRes.status + ')');

    localStorage.setItem(WP_URL_KEY, info.pushUrl);
    $('wp-url').value = info.pushUrl;
    await refreshWebPushUi();
    const sent = await sendCmd(
      { cmd: 'push_cfg', token: info.pushUrl, url: `${location.origin}${location.pathname}`, test: true },
      '本机推送已开启，正在发测试通知…',
    );
    setWpLog(sent ? '✅ 本机已订阅并同步给设备！正常 2 秒内会弹出测试通知。' : '⚠️ 本机已订阅，但设备当前离线，等连上后再点一次即可同步给设备。');
  } catch (err) {
    const m = '开启失败：' + (err.message || err);
    setWpLog(m); toast(m);
  } finally {
    btn.disabled = false;
  }
});

$('btn-wp-disable').addEventListener('click', async () => {
  try {
    const reg = await navigator.serviceWorker.ready;
    const sub = await reg.pushManager.getSubscription();
    const info = parseWorkerPushUrl($('wp-url').value.trim() || localStorage.getItem(WP_URL_KEY) || '', S.cfg?.petId || 'puppy01');
    if (sub) {
      if (info) {
        fetch(`${info.base}/unsubscribe?secret=${encodeURIComponent(info.secret)}`, {
          method: 'POST',
          headers: { 'Content-Type': 'application/json' },
          body: JSON.stringify({ petId: info.petId, endpoint: sub.endpoint }),
        }).catch(() => {});
      }
      await sub.unsubscribe();
    }
    await refreshWebPushUi();
    toast('已关闭本机推送');
  } catch (err) {
    toast('关闭失败：' + (err.message || err));
  }
});

if ('serviceWorker' in navigator) {
  navigator.serviceWorker.addEventListener('message', (e) => {
    if (e.data?.type === 'push-open') {
      showTab('chat');
      requestInbox(true);
      requestLog();
    }
  });
}
refreshWebPushUi();
$('btn-ota').addEventListener('click', () => {
  const url = $('ota-url').value.trim();
  if (!/^https?:\/\/\S+/.test(url)) { toast('请输入 http:// 或 https:// 固件地址'); return; }
  if (!confirm('确认推送固件升级？设备电量需 ≥ 30% 且升级期间请勿断电。')) return;
  sendCmd({ cmd: 'ota', url }, '已发送升级指令，请查看设备屏幕');
});

// ================= events / log =================
let logStall = 0;
let logFirst = false, logRetries = 0;
function requestLog() {
  if (!mqtt.connected || logStall) return;
  logFirst = true; // the first batch of a response may start past lastSeq+1 (ring-buffer eviction)
  mqtt.publish('log/req', { since_seq: S.lastSeq }).catch(() => {});
  $('log-sync').textContent = '同步中…';
  logStall = setTimeout(() => { logStall = 0; }, 5000);
}
$('btn-log-sync').addEventListener('click', () => { clearTimeout(logStall); logStall = 0; requestLog(); });

async function storeEvents(list) {
  const fresh = [];
  for (const e of list) {
    // untrusted payload: integer seq; a malformed type is replaced (not the whole event dropped)
    // so the seq still counts for log contiguity
    if (!e || !Number.isInteger(e.seq) || S.events.has(e.seq)) continue;
    const type = typeof e.type === 'string' && /^[a-z_]{1,24}$/.test(e.type) ? e.type : 'unknown';
    const ev = { seq: e.seq, ts: Number(e.ts) || nowSec(), type, data: e.data && typeof e.data === 'object' ? e.data : {} };
    S.events.set(ev.seq, ev);
    fresh.push(ev);
  }
  if (fresh.length) {
    await db.putMany('events', fresh);
    if (S.events.size > MAX_EVENTS + 200) {
      await db.trim('events', MAX_EVENTS);
      [...S.events.keys()].sort((a, b) => a - b).slice(0, S.events.size - MAX_EVENTS).forEach((k) => S.events.delete(k));
    }
  }
  return fresh;
}

async function setLastSeq(n) {
  if (n <= S.lastSeq) return;
  S.lastSeq = n;
  await db.put('kv', n, 'lastSeq');
}

// lastSeq = highest seq up to which we hold every event, so log/req never skips a hole.
async function advanceSeq() {
  let n = S.lastSeq;
  while (S.events.has(n + 1)) n++;
  await setLastSeq(n);
}
const maxSeq = () => { let m = 0; for (const k of S.events.keys()) if (k > m) m = k; return m; };

async function onEvent(e) {
  if (!e || !Number.isInteger(e.seq)) return;
  const fresh = await storeEvents([e]);
  await advanceSeq();
  if (e.seq > S.lastSeq) requestLog(); // gap: backfill (QoS0 uplink may drop)
  afterEvents(fresh);
}

async function onLog(r) {
  if (!r || !Array.isArray(r.events)) return;
  const fresh = await storeEvents(r.events);
  const seqs = r.events.map((e) => e.seq).filter(Number.isInteger);
  if (logFirst) {
    // older events fell out of the device's ring: accept the jump once, at the start of a response
    const first = seqs.length ? Math.min(...seqs) : (Number(r.upto) || 0) + 1;
    if (first > S.lastSeq + 1) await setLastSeq(first - 1);
    logFirst = false;
  }
  const before = S.lastSeq;
  await advanceSeq();
  if (S.lastSeq > before) logRetries = 0;
  clearTimeout(logStall);
  logStall = 0;
  if (r.more) {
    // device streams the next batch by itself; if it stalls, ask again from where we are
    logStall = setTimeout(() => { logStall = 0; requestLog(); }, 2000);
  } else if (maxSeq() > S.lastSeq && logRetries++ < 3) {
    requestLog(); // a middle batch was lost (QoS0): fetch the hole again
  } else {
    S.logSyncAt = nowSec();
  }
  afterEvents(fresh);
}

function afterEvents(fresh) {
  renderLogSync();
  if (!fresh.length) return;
  if (S.tab === 'log') renderLog(); else $('badge-log').hidden = false;
  renderDeviceLast();
  const miss = fresh.filter((e) => e.type === 'miss_you' && e.seq > S.missAck && nowSec() - e.ts < 1800).pop();
  if (miss) showMiss(miss);
  // If event log reveals device-sent messages missing locally, pull them via inbox/req
  const missingOut = fresh.some((e) =>
    (e.type === 'reply_sent' && e.data?.id && !S.msgs.has(e.data.id)) ||
    (e.type === 'voice_sent' && e.data?.id && !voiceDone(e.data.id)));
  if (missingOut) requestInbox();
}

function renderLogSync() {
  $('log-sync').textContent = logStall ? '同步中…' : S.logSyncAt ? `已同步到 #${S.lastSeq} · ${fmtHM(S.logSyncAt)}` : `本地 ${S.events.size} 条`;
}

function dayLabel(sec) {
  const d = new Date(sec * 1000); d.setHours(0, 0, 0, 0);
  const t = new Date(); t.setHours(0, 0, 0, 0);
  const diff = Math.round((t - d) / 86400000);
  return diff === 0 ? '今天' : diff === 1 ? '昨天' : diff === 2 ? '前天' : `${d.getMonth() + 1}月${d.getDate()}日`;
}

function renderLog() {
  const groups = groupEvents([...S.events.values()]).slice(0, 300);
  let html = '', lastDay = '';
  for (const g of groups) {
    const day = dayLabel(g.last.ts);
    if (day !== lastDay) { html += `<li class="day">${day}</li>`; lastDay = day; }
    const info = eventInfo(g.last.type);
    html += `<li class="ev ev-${esc(g.last.type)}"><time>${fmtHM(g.last.ts)}</time><span class="ev-emo">${info.emoji}</span>` +
      `<span class="ev-text">${esc(info.text(S.who, g.last.data))}${g.count > 1 ? ` <b class="x">×${g.count}</b>` : ''}</span></li>`;
  }
  $('timeline').innerHTML = html || '<li class="empty">还没有互动记录<br><small>她摸摸小分身、喂它吃饭，这里都会记下来</small></li>';
  renderReport();
  renderLogSync();
}

const WD = '日一二三四五六';
function renderReport() {
  const w = weekly([...S.events.values()]);
  $('report-summary').textContent = weeklySummary(w, S.who);
  $('report-total').textContent = `共 ${w.total} 次`;
  const max = Math.max(1, ...w.days.map((d) => d.count));
  $('report-chart').innerHTML = w.days.map((d, i) =>
    `<div class="col${i === 6 ? ' today' : ''}"><small>${d.count || ''}</small><i style="height:${(d.count / max) * 100}%"></i><span>${i === 6 ? '今' : WD[d.date.getDay()]}</span></div>`).join('');
  const types = Object.entries(w.byType).sort((a, b) => b[1] - a[1]);
  const tmax = Math.max(1, ...types.map((t) => t[1]));
  $('report-types').innerHTML = types.map(([t, n]) => {
    const info = eventInfo(t);
    return `<li data-type="${esc(t)}"><span>${info.emoji} ${esc(info.name)}</span><div class="bar"><i style="width:${(n / tmax) * 100}%"></i></div><b>${n}</b></li>`;
  }).join('') || '<li class="empty">最近 7 天还没有记录</li>';
}

document.querySelectorAll('.seg-btn').forEach((b) => b.addEventListener('click', () => {
  document.querySelectorAll('.seg-btn').forEach((x) => x.classList.toggle('on', x === b));
  $('seg-timeline').hidden = b.dataset.seg !== 'timeline';
  $('seg-report').hidden = b.dataset.seg !== 'report';
}));

// ================= 想你 =================
let missShown = null;
function showMiss(e) {
  missShown = e;
  $('miss-title').textContent = `${S.who}在想你`;
  $('miss-time').textContent = fmtHM(e.ts);
  $('miss-banner').hidden = false;
  document.body.classList.add('missing');
  if (navigator.vibrate) navigator.vibrate([200, 100, 200, 100, 400]);
}
async function closeMiss() {
  $('miss-banner').hidden = true;
  document.body.classList.remove('missing');
  if (missShown?.fromMailbox && mqtt.connected) {
    mqtt.publish('mb/from/_miss', '', { retain: true }).catch(() => {});
  }
  if (missShown && missShown.seq) { S.missAck = Math.max(S.missAck, missShown.seq); await db.put('kv', S.missAck, 'missAck'); }
}
$('btn-miss-back').addEventListener('click', async () => {
  if (await sendCmd({ cmd: 'miss_back' }, `已告诉${S.who}：我也想你 💗`)) closeMiss();
});
$('btn-miss-close').addEventListener('click', closeMiss);

// ================= URL quick sync =================
async function quickSync(params) {
  const act = params.get('act');
  const durRaw = params.get('dur');
  const p = presenceFor(act, durRaw === null || durRaw === '' ? undefined : +durRaw);
  const label = params.get('label');
  if (label && p.mode === 'sync') p.label = label.slice(0, 16);
  history.replaceState(null, '', location.pathname); // don't re-sync on reload
  const q = $('quick');
  setAv($('quick-av'), p.mode === 'sync' ? actInfo(p.act).anim : 'idle');
  $('quick-title').textContent = '正在同步…';
  $('quick-sub').textContent = p.mode === 'sync' ? p.label : '自由模式';
  q.hidden = false;
  q.dataset.state = 'pending';
  await setPresence(p);
  $('quick-title').textContent = '已同步 ✓';
  $('quick-sub').textContent = p.mode === 'sync' ? `${p.label}${p.until ? ' · ' + fmtRemain(p.until) : ''}` : '自由模式';
  q.dataset.state = 'done';
  setTimeout(() => { q.hidden = true; }, 2500);
}
$('quick').addEventListener('click', () => { $('quick').hidden = true; });

// ================= boot =================
async function boot() {
  renderActs();
  let imported = false;
  if (location.hash.includes('cfg=')) {
    const parsed = decodeCfgHash(location.hash);
    history.replaceState(null, '', location.pathname + location.search);
    if (parsed) {
      localStorage.setItem(CFG_KEY, JSON.stringify(parsed));
      imported = true;
    }
  }
  S.cfg = loadCfg();
  const params = new URLSearchParams(location.search);
  if (!S.cfg || !S.cfg.broker) {
    openConfig(params.get('act') ? '先填好连接信息，保存后会自动同步状态。' : '第一次使用，先连上 broker 吧。');
    return;
  }
  if (imported) toast('已导入连接配置 ✓');
  S.who = S.cfg.who || '她';
  $('chat-input').placeholder = `想对${S.who}说的话…`;
  await db.openDb(S.cfg.petId);
  S.lastSeq = (await db.get('kv', 'lastSeq')) || 0;
  S.missAck = (await db.get('kv', 'missAck')) || 0;
  for (const e of await db.all('events')) S.events.set(e.seq, e);
  const msgs = (await db.all('msgs')).sort((a, b) => a.at - b.at);
  for (const m of msgs.slice(0, Math.max(0, msgs.length - MAX_MSGS))) await db.del('msgs', m.id);
  for (const m of msgs.slice(-MAX_MSGS)) { S.msgs.set(m.id, m); renderMsg(m); }
  updateBadges();
  renderPresence();
  renderLog();
  showTab(['chat', 'me', 'device', 'log'].includes(params.get('tab')) ? params.get('tab') : 'chat');
  scrollChat(true);
  mqtt.connect(S.cfg);
  if (params.get('act')) quickSync(params);
}

boot();
window.__companion = { S, mqtt }; // debugging / e2e introspection
