// protocol.js — pure helpers for docs/07-companion-protocol.md (no DOM, no network).

export const VOICE_SR_OUT = 8000;      // phone -> device (§3.1)
export const VOICE_MAX_MS = 20000;     // §3.1
export const CHUNK_SAMPLES = 1024;     // §3.3
export const WUF2_HEADER = 36;
export const ASSEMBLY_TIMEOUT_MS = 10000; // §3.2

// §1: <prefix>_<base36 ms>_<4 random>
export function makeId(prefix = 'p') {
  const rnd = Math.random().toString(36).slice(2, 6).padEnd(4, '0');
  return `${prefix}_${Date.now().toString(36)}_${rnd}`;
}

export const nowSec = () => Math.floor(Date.now() / 1000);

// §3.3 — one WUF2 frame
export function encodeWuf2(id, seq, total, sr, int16) {
  const out = new Uint8Array(WUF2_HEADER + int16.length * 2);
  const dv = new DataView(out.buffer);
  out.set([0x57, 0x55, 0x46, 0x32], 0); // 'WUF2'
  dv.setUint16(4, sr, true);
  out[6] = 1;
  out[7] = 16;
  dv.setUint16(8, seq, true);
  dv.setUint16(10, total, true);
  for (let i = 0; i < Math.min(id.length, 24); i++) out[12 + i] = id.charCodeAt(i) & 0x7f;
  for (let i = 0; i < int16.length; i++) dv.setInt16(WUF2_HEADER + i * 2, int16[i], true);
  return out;
}

export function decodeWuf2(buf) {
  const b = buf instanceof Uint8Array ? buf : new Uint8Array(buf);
  if (b.length < WUF2_HEADER || b[0] !== 0x57 || b[1] !== 0x55 || b[2] !== 0x46 || b[3] !== 0x32) return null;
  const dv = new DataView(b.buffer, b.byteOffset, b.byteLength);
  let id = '';
  for (let i = 12; i < 36 && b[i]; i++) id += String.fromCharCode(b[i]);
  const n = (b.length - WUF2_HEADER) >> 1;
  const pcm = new Int16Array(n);
  for (let i = 0; i < n; i++) pcm[i] = dv.getInt16(WUF2_HEADER + i * 2, true);
  return { sr: dv.getUint16(4, true), ch: b[6], bits: b[7], seq: dv.getUint16(8, true), total: dv.getUint16(10, true), id, pcm };
}

// Split a whole recording into WUF2 frames.
export function chunkVoice(id, int16, sr = VOICE_SR_OUT) {
  const total = Math.max(1, Math.ceil(int16.length / CHUNK_SAMPLES));
  const frames = [];
  for (let s = 0; s < total; s++) {
    frames.push(encodeWuf2(id, s, total, sr, int16.subarray(s * CHUNK_SAMPLES, (s + 1) * CHUNK_SAMPLES)));
  }
  return frames;
}

// §3.2 — reassemble; missing chunks become silence. `chunks` is Map<seq, Int16Array>.
export function assembleVoice(chunks, total, expectSamples = 0) {
  const guess = expectSamples - (total - 1) * CHUNK_SAMPLES; // from meta dur_ms, if known
  const lastLen = chunks.has(total - 1) ? chunks.get(total - 1).length
    : guess > 0 && guess <= CHUNK_SAMPLES ? guess : CHUNK_SAMPLES;
  const lens = [];
  for (let s = 0; s < total; s++) lens.push(chunks.has(s) ? chunks.get(s).length : (s === total - 1 ? lastLen : CHUNK_SAMPLES));
  const out = new Int16Array(lens.reduce((a, b) => a + b, 0));
  let off = 0;
  for (let s = 0; s < total; s++) {
    if (chunks.has(s)) out.set(chunks.get(s), off);
    off += lens[s];
  }
  return { pcm: out, partial: chunks.size < total };
}

// §4 table. anim = sprite name in web/avatar/.
export const ACTS = [
  { act: 'xmas',    label: '圣诞快乐',   emoji: '🎄', anim: 'xmas',      dur: 0, featured: true, sub: '圣诞限定 · 圣诞帽 + 圣诞树 + 满屏飘雪' },
  { act: 'eat',     label: '我在吃饭',   emoji: '🍚', anim: 'eat',       dur: 60 },
  { act: 'hungry',  label: '我饿啦',     emoji: '🤤', anim: 'hungry',    dur: 30 },
  { act: 'drink',   label: '在喝奶茶',   emoji: '🧋', anim: 'drink',     dur: 30 },
  { act: 'work',    label: '我在上班',   emoji: '💼', anim: 'work',      dur: 0 },
  { act: 'code',    label: '我在写代码', emoji: '💻', anim: 'coding',    dur: 0 },
  { act: 'drive',   label: '在开车',     emoji: '🚗', anim: 'drive',     dur: 60 },
  { act: 'music',   label: '我在听歌',   emoji: '🎧', anim: 'headphone', dur: 120 },
  { act: 'game',    label: '打游戏中',   emoji: '🎮', anim: 'game',      dur: 60 },
  { act: 'movie',   label: '在看剧',     emoji: '🍿', anim: 'movie',     dur: 120 },
  { act: 'workout', label: '在运动',     emoji: '🏃', anim: 'workout',   dur: 60 },
  { act: 'tired',   label: '好累呀',     emoji: '😮‍💨', anim: 'tired',     dur: 60 },
  { act: 'sleep',   label: '我睡啦',     emoji: '🌙', anim: 'sleep',     dur: 'morning' },
  { act: 'miss',    label: '想你了',     emoji: '💗', anim: 'pet',       dur: 10 },
  { act: 'hug',     label: '抱抱',       emoji: '🫂', anim: 'hug',       dur: 15 },
  { act: 'happy',   label: '好开心',     emoji: '😆', anim: 'happy',     dur: 30 },
  { act: 'sad',     label: '有点难过',   emoji: '🥺', anim: 'sad',       dur: 30 },
  { act: 'angry',   label: '哼',         emoji: '😤', anim: 'angry',     dur: 30 },
  { act: 'idle',    label: '在发呆',     emoji: '💭', anim: 'idle',      dur: 30 },
];
export const actInfo = (act) => ACTS.find((a) => a.act === act) || ACTS[ACTS.length - 1];

// until for an act. durMin: undefined = table default, 0 = manual, n = minutes.
export function presenceFor(act, durMin, now = new Date()) {
  if (act === 'free') return { mode: 'free', since: Math.floor(now / 1000) };
  const a = actInfo(act);
  const since = Math.floor(now / 1000);
  let d = durMin === undefined || durMin === null ? a.dur : durMin;
  let until = 0;
  if (d === 'morning') {
    const t = new Date(now);
    t.setHours(8, 0, 0, 0);
    if (t <= now) t.setDate(t.getDate() + 1);
    until = Math.floor(t / 1000);
  } else if (d > 0) {
    until = since + Math.round(d * 60);
  }
  return { mode: 'sync', act: a.act, label: a.label, since, until };
}

// §6 events -> Chinese. `who` is the partner pronoun (她/他/TA).
export const EVENT_INFO = {
  pat:        { emoji: '🫳', name: '摸头',   text: (w) => `${w}摸了摸你的头` },
  feed:       { emoji: '🍚', name: '喂食',   text: (w, d) => d.item === 'snack' ? `${w}给你吃了零食` : `${w}喂你吃了饭` },
  play:       { emoji: '⚽', name: '玩球',   text: (w) => `${w}陪你玩了球` },
  poke:       { emoji: '👉', name: '拍一拍', text: (w) => `${w}拍了拍你` },
  dizzy:      { emoji: '😵', name: '摇晕',   text: (w) => `${w}把你摇晕了` },
  miss_you:   { emoji: '💗', name: '想你',   text: (w) => `${w}说想你了` },
  read:       { emoji: '👀', name: '看消息', text: (w) => `${w}看了你的消息` },
  played:     { emoji: '🎧', name: '听语音', text: (w) => `${w}听了你的语音` },
  voice_sent: { emoji: '🎙', name: '发语音', text: (w) => `${w}给你发了语音` },
  reply_sent: { emoji: '💬', name: '回复',   text: (w, d) => `${w}回复了「${d.text || '…'}」` },
  sleep:      { emoji: '😴', name: '哄睡',   text: (w) => `${w}把你扣下睡觉了` },
  wake:       { emoji: '🌤', name: '叫醒',   text: (w) => `${w}把你叫醒了` },
  boot:        { emoji: '🔌', name: '开机',   text: () => '设备开机了' },
  low_battery: { emoji: '🪫', name: '低电量', text: (_w, d) => `设备电量偏低（${d.battery ?? '?'}%）` },
  unknown:     { emoji: '•',  name: '其他',   text: () => '一次未知的互动' },
};
export const eventInfo = (t) => EVENT_INFO[t] || { emoji: '•', name: String(t), text: () => String(t) };

const MERGE_GAP_S = 30 * 60;
// Merge consecutive same-kind events (seq order). Returns newest-first groups.
export function groupEvents(events) {
  const sorted = [...events].sort((a, b) => a.seq - b.seq);
  const groups = [];
  for (const e of sorted) {
    const key = e.type + '|' + (e.data?.item || e.data?.text || '');
    const g = groups[groups.length - 1];
    if (g && g.key === key && e.ts - g.last.ts <= MERGE_GAP_S && sameDay(g.last.ts, e.ts)) {
      g.count++;
      g.last = e;
    } else {
      groups.push({ key, first: e, last: e, count: 1 });
    }
  }
  return groups.reverse();
}

const sameDay = (a, b) => new Date(a * 1000).toDateString() === new Date(b * 1000).toDateString();

// Weekly report over the last 7 local days (today included).
export function weekly(events, now = new Date()) {
  const start = new Date(now);
  start.setHours(0, 0, 0, 0);
  start.setDate(start.getDate() - 6);
  const days = [];
  for (let i = 0; i < 7; i++) {
    const d = new Date(start);
    d.setDate(start.getDate() + i);
    days.push({ date: d, count: 0 });
  }
  const byType = {};
  const hours = new Array(24).fill(0);
  for (const e of events) {
    if (e.type === 'boot' || e.type === 'low_battery') continue;
    const t = new Date(e.ts * 1000);
    const idx = Math.round((new Date(t).setHours(0, 0, 0, 0) - start) / 86400000); // round: DST days are 23/25 h
    if (idx < 0 || idx > 6) continue;
    days[idx].count++;
    byType[e.type] = (byType[e.type] || 0) + 1;
    hours[t.getHours()]++;
  }
  const total = days.reduce((a, d) => a + d.count, 0);
  return { days, byType, total, peakHour: total ? hours.indexOf(Math.max(...hours)) : -1 };
}

export function weeklySummary(w, who = '她') {
  if (!w.total) return `这周${who}还没和小分身互动，发条消息逗逗${who}吧～`;
  const top = Object.entries(w.byType).sort((a, b) => b[1] - a[1])[0];
  const parts = [`这周${who}和你互动了 ${w.total} 次`];
  parts.push(`最常${eventInfo(top[0]).name}（${top[1]} 次）`);
  if (w.byType.miss_you) parts.push(`想了你 ${w.byType.miss_you} 次`);
  if (w.peakHour >= 0) parts.push(`最爱在 ${w.peakHour} 点来找你`);
  return parts.join('，') + ' 💕';
}

// "定时 · 明早 08:00"
export function fmtSchedule(sec, now = new Date()) {
  const t = new Date(sec * 1000);
  const d0 = new Date(now); d0.setHours(0, 0, 0, 0);
  const d1 = new Date(t); d1.setHours(0, 0, 0, 0);
  const diff = Math.round((d1 - d0) / 86400000);
  const h = t.getHours();
  const hm = `${pad2(h)}:${pad2(t.getMinutes())}`;
  const part = h < 5 ? '凌晨' : h < 11 ? '早' : h < 13 ? '中午' : h < 18 ? '下午' : '晚';
  const day = diff === 0 ? '今' : diff === 1 ? '明' : diff === 2 ? '后天' : `${t.getMonth() + 1}月${t.getDate()}日`;
  const short = (day === '今' || day === '明') && (part === '早' || part === '晚');
  const dayWord = day === '今' ? '今天' : day === '明' ? '明天' : day;
  return `定时 · ${short ? day + part : dayWord + (part.length === 1 ? part + '上' : part)} ${hm}`;
}

export const pad2 = (n) => (n < 10 ? '0' : '') + n;
export const fmtHM = (sec) => { const d = new Date(sec * 1000); return `${pad2(d.getHours())}:${pad2(d.getMinutes())}`; };

export function fmtAgo(sec, now = Date.now() / 1000) {
  const s = Math.max(0, Math.round(now - sec));
  if (s < 60) return '刚刚';
  if (s < 3600) return `${Math.floor(s / 60)} 分钟前`;
  if (s < 86400) return `${Math.floor(s / 3600)} 小时前`;
  return `${Math.floor(s / 86400)} 天前`;
}

export function fmtRemain(untilSec, now = Date.now() / 1000) {
  const s = Math.max(0, Math.round(untilSec - now));
  if (s < 60) return '不到 1 分钟';
  const h = Math.floor(s / 3600), m = Math.floor((s % 3600) / 60);
  return h ? `${h} 小时 ${m} 分` : `${m} 分钟`;
}

// One-tap config share via URL #cfg=<base64url> (hash never hits HTTP server logs).
export function encodeCfgHash(cfg) {
  const obj = {
    b: String(cfg?.broker || '').trim(),
    u: String(cfg?.username || ''),
    p: String(cfg?.password || ''),
    i: String(cfg?.petId || 'puppy01').trim() || 'puppy01',
    w: ['她', '他', 'TA'].includes(cfg?.who) ? cfg.who : '她',
  };
  const bytes = new TextEncoder().encode(JSON.stringify(obj));
  let bin = '';
  for (const b of bytes) bin += String.fromCharCode(b);
  return btoa(bin).replace(/\+/g, '-').replace(/\//g, '_').replace(/=+$/, '');
}

export function decodeCfgHash(hash) {
  const raw = String(hash || '').replace(/^#/, '');
  const m = raw.match(/(?:^|&)cfg=([A-Za-z0-9_-]+)/);
  const tok = m ? m[1] : (/^[A-Za-z0-9_-]+$/.test(raw) ? raw : '');
  if (!tok) return null;
  try {
    const pad = tok.replace(/-/g, '+').replace(/_/g, '/') + '='.repeat((4 - (tok.length % 4)) % 4);
    const bin = atob(pad);
    const bytes = Uint8Array.from(bin, (c) => c.charCodeAt(0));
    const o = JSON.parse(new TextDecoder().decode(bytes));
    const broker = String(o?.b || '').trim();
    if (!/^wss?:\/\//.test(broker)) return null;
    return {
      broker,
      username: String(o?.u || ''),
      password: String(o?.p || ''),
      petId: String(o?.i || 'puppy01').trim() || 'puppy01',
      who: ['她', '他', 'TA'].includes(o?.w) ? o.w : '她',
    };
  } catch {
    return null;
  }
}

export function b64uToUint8(str) {
  const s = String(str || '').replace(/-/g, '+').replace(/_/g, '/');
  const pad = s + '='.repeat((4 - (s.length % 4)) % 4);
  const bin = atob(pad);
  const out = new Uint8Array(bin.length);
  for (let i = 0; i < bin.length; i++) out[i] = bin.charCodeAt(i);
  return out;
}

export function parseWorkerPushUrl(raw, fallbackPetId = 'puppy01') {
  try {
    const u = new URL(String(raw || '').trim());
    if (u.protocol !== 'https:' && u.protocol !== 'http:') return null;
    const secret = u.searchParams.get('secret') || '';
    if (!secret) return null;
    const m = u.pathname.replace(/\/+$/, '').match(/^\/push(?:\/([A-Za-z0-9_-]{1,23}))?$/);
    if (!m) return null;
    const petId = m[1] || fallbackPetId || 'puppy01';
    const base = u.origin;
    const pushUrl = `${base}/push/${petId}?secret=${encodeURIComponent(secret)}`;
    return { base, secret, petId, pushUrl };
  } catch {
    return null;
  }
}

// Encode mono Int16 PCM to a standard 44-byte RIFF/WAVE file with gentle voice AGC.
// Using <audio> + WAV Blob plays reliably on iOS Safari even with the Silent Switch ON.
export function encodeWav(int16, sr = 16000) {
  const n = int16.length;
  let peak = 0;
  for (let i = 0; i < n; i++) {
    const v = int16[i] < 0 ? -int16[i] : int16[i];
    if (v > peak) peak = v;
  }
  const silent = peak < 30;
  const gain = !silent && peak < 24000 ? Math.min(12, 24000 / peak) : 1;
  const buf = new ArrayBuffer(44 + n * 2);
  const dv = new DataView(buf);
  const wr = (off, s) => { for (let i = 0; i < s.length; i++) dv.setUint8(off + i, s.charCodeAt(i)); };
  wr(0, 'RIFF');
  dv.setUint32(4, 36 + n * 2, true);
  wr(8, 'WAVE');
  wr(12, 'fmt ');
  dv.setUint32(16, 16, true);         // PCM chunk size
  dv.setUint16(20, 1, true);          // PCM format
  dv.setUint16(22, 1, true);          // mono
  dv.setUint32(24, sr, true);         // sample rate
  dv.setUint32(28, sr * 2, true);     // byte rate
  dv.setUint16(32, 2, true);          // block align
  dv.setUint16(34, 16, true);         // bits per sample
  wr(36, 'data');
  dv.setUint32(40, n * 2, true);
  for (let i = 0; i < n; i++) {
    let s = gain === 1 ? int16[i] : Math.round(int16[i] * gain);
    if (s > 32767) s = 32767;
    else if (s < -32768) s = -32768;
    dv.setInt16(44 + i * 2, s, true);
  }
  return { wav: new Uint8Array(buf), peak, gain, silent };
}
