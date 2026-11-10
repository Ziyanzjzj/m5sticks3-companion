// mock-device.mjs — Node stand-in for the M5StickS3 firmware, device side of docs/07-companion-protocol.md.
// Written independently of web/protocol.js so the e2e test actually cross-checks the wire format.
import mqtt from 'mqtt';
import { EventEmitter } from 'node:events';

const ACT_ANIM = { eat: 'eat', work: 'coding', code: 'coding', commute: 'walk', music: 'headphone', rest: 'sit',
  sleep: 'sleep', miss: 'pet', happy: 'happy', sad: 'sad', angry: 'angry', idle: 'sit' };
const nowSec = () => Math.floor(Date.now() / 1000);
let idn = 0;
const makeId = () => `d_${Date.now().toString(36)}_${(1000 + (idn++ % 9000)).toString(36).padStart(4, '0')}`;

export function encodeWuf2(id, seq, total, sr, pcm /* Int16Array */) {
  const b = Buffer.alloc(36 + pcm.length * 2);
  b.write('WUF2', 0, 'ascii');
  b.writeUInt16LE(sr, 4); b[6] = 1; b[7] = 16;
  b.writeUInt16LE(seq, 8); b.writeUInt16LE(total, 10);
  b.write(id, 12, 24, 'ascii');
  for (let i = 0; i < pcm.length; i++) b.writeInt16LE(pcm[i], 36 + i * 2);
  return b;
}

export function decodeWuf2(b) {
  if (b.length < 36 || b.toString('ascii', 0, 4) !== 'WUF2') return null;
  const id = b.toString('ascii', 12, 36).replace(/\0+$/, '');
  let peak = 0;
  for (let o = 36; o + 1 < b.length; o += 2) peak = Math.max(peak, Math.abs(b.readInt16LE(o)));
  return { sr: b.readUInt16LE(4), ch: b[6], bits: b[7], seq: b.readUInt16LE(8), total: b.readUInt16LE(10), id, samples: (b.length - 36) / 2, bytes: b.length, peak };
}

export class MockDevice extends EventEmitter {
  constructor({ url, petId, heartbeatMs = 7000 }) {
    super();
    Object.assign(this, { url, petId, heartbeatMs });
    this.p = `pet/${petId}/`;
    this.seq = 1000;
    this.ring = [];             // ≥500 events
    this.presence = null;
    this.inbox = new Map();     // id -> { meta, frames: [], complete, delivered }
    this.cmds = [];
    this.myReceipts = [];       // receipt/to-pet
    this.logReqs = [];
    this.presenceLog = [];      // every presence payload { raw, retain }
    this.stats = { food: 72, mood: 80, energy: 64, love: 91 };
    this.battery = 87;
    this.anim = 'idle';
    this.t0 = Date.now();
  }

  start() {
    this.c = mqtt.connect(this.url, {
      clientId: `pet-${this.petId}`, clean: false, reconnectPeriod: 300, keepalive: 30,
      will: { topic: this.p + 'online', payload: '0', retain: true, qos: 0 },
    });
    this.c.on('connect', () => {
      this.c.subscribe(['presence', 'inbox/to-pet', 'voice/to-pet', 'receipt/to-pet', 'log/req', 'cmd'].map((s) => this.p + s), { qos: 1 });
      this.pub('online', '1', true);
      this.pubStatus();
      this.emit('connected');
    });
    this.c.on('message', (t, payload, packet) => this.onMessage(t.slice(this.p.length), payload, packet));
    this.hb = setInterval(() => this.pubStatus(), this.heartbeatMs);
    return new Promise((r) => this.once('connected', r));
  }

  pub(suffix, payload, retain = false) {
    // device uplink is QoS0 (PubSubClient)
    this.c.publish(this.p + suffix, typeof payload === 'string' || Buffer.isBuffer(payload) ? payload : JSON.stringify(payload), { qos: 0, retain });
  }

  pubStatus() {
    const unread = [...this.inbox.values()].filter((m) => m.complete && !m.opened).length;
    this.pub('status', {
      fw: '2.0.0-mock', ts: nowSec(), uptime: Math.floor((Date.now() - this.t0) / 1000),
      battery: this.battery, charging: false, rssi: -55, anim: this.anim,
      mode: this.presence?.mode || 'free', act: this.presence?.act || '', unread, page: 'pet', asleep: false,
      stats: this.stats, time_synced: true, last_event_seq: this.seq,
    }, true);
  }

  event(type, data = {}, ts = nowSec()) {
    const e = { seq: ++this.seq, ts, type, data };
    this.ring.push(e);
    if (this.ring.length > 600) this.ring.shift();
    return e;
  }

  // Realtime event (also logged). `silent` = log only, simulating a lost QoS0 uplink.
  fire(type, data = {}, { ts, silent = false } = {}) {
    const e = this.event(type, data, ts);
    if (!silent) this.pub('event', e);
    return e;
  }

  onMessage(suffix, payload, packet) {
    const j = () => { try { return JSON.parse(payload.toString()); } catch { return null; } };
    switch (suffix) {
      case 'presence': {
        this.presenceLog.push({ raw: payload.toString(), retain: packet.retain });
        const p = payload.length ? j() : null;
        this.presence = p;
        this.anim = p && p.mode === 'sync' ? ACT_ANIM[p.act] || 'sit' : 'idle';
        this.pubStatus();
        this.emit('presence', p);
        break;
      }
      case 'inbox/to-pet': {
        const m = j();
        if (!m?.id) return;
        const rec = this.rec(m.id);
        rec.meta = m;
        if (m.type === 'text') rec.complete = true;
        this.checkInbox(m.id);
        break;
      }
      case 'voice/to-pet': {
        const f = decodeWuf2(payload);
        if (!f) { this.emit('bad-frame', payload); return; }
        const rec = this.rec(f.id);
        rec.frames.push(f);
        this.checkInbox(f.id);
        break;
      }
      case 'receipt/to-pet': this.myReceipts.push(j()); this.emit('my-receipt', j()); break;
      case 'cmd': this.cmds.push(j()); this.emit('cmd', j()); break;
      case 'log/req': this.onLogReq(j()); break;
    }
  }

  rec(id) {
    if (!this.inbox.has(id)) this.inbox.set(id, { meta: null, frames: [], complete: false, delivered: false, opened: false, arrived: Date.now() });
    return this.inbox.get(id);
  }

  checkInbox(id) {
    const r = this.inbox.get(id);
    if (r.meta?.type === 'voice') {
      const seqs = new Set(r.frames.map((f) => f.seq));
      if (seqs.size >= r.meta.chunks) r.complete = true;
      clearTimeout(r.timer);
      if (!r.complete) r.timer = setTimeout(() => { r.complete = true; r.partial = true; this.deliver(id); }, 10000);
    }
    if (r.complete) this.deliver(id);
  }

  deliver(id) {
    const r = this.inbox.get(id);
    if (r.delivered) return;
    r.delivered = true;
    this.stats.mood = Math.min(100, this.stats.mood + 5);
    this.pub('receipt', { id, status: 'delivered', ts: nowSec() });
    this.pubStatus();
    this.emit('delivered', id, r);
  }

  // test controls: she opens a text / plays a voice
  open(id) {
    const r = this.inbox.get(id);
    r.opened = true;
    const status = r.meta.type === 'voice' ? 'played' : 'read';
    this.pub('receipt', { id, status, ts: nowSec() });
    this.fire(status, status === 'played' ? { id, dur_ms: r.meta.dur_ms } : { id });
    this.pubStatus();
  }

  onLogReq(req) {
    this.logReqs.push(req);
    const since = req?.since_seq ?? 0;
    const evs = this.ring.filter((e) => e.seq > since);
    if (!evs.length) { this.pub('log', { events: [], upto: this.seq, more: false }); return; }
    for (let i = 0; i < evs.length; i += 20) {
      const batch = evs.slice(i, i + 20);
      if (this.dropLogBatches?.delete(i / 20)) continue; // test hook: lose this QoS0 batch once
      this.pub('log', { events: batch, upto: batch[batch.length - 1].seq, more: i + 20 < evs.length });
    }
  }

  quickReply(text) {
    const id = makeId();
    this.pub('inbox/from-pet', { id, type: 'text', text, ts: nowSec(), show_at: 0 });
    this.fire('reply_sent', { id, text });
    return id;
  }

  // 16 kHz device voice. order: 'meta-first' | 'chunks-first' | 'shuffled'. drop: seqs to omit.
  // id/silent: re-send an existing id as all-zero audio (late duplicate)
  sendVoice(durMs = 1500, { order = 'meta-first', drop = [], id = makeId(), silent = false } = {}) {
    const sr = 16000, n = Math.round((durMs * sr) / 1000);
    const pcm = new Int16Array(n);
    for (let i = 0; i < n && !silent; i++) pcm[i] = Math.round(8000 * Math.sin((2 * Math.PI * 440 * i) / sr));
    const total = Math.ceil(n / 1024);
    let frames = [];
    for (let s = 0; s < total; s++) if (!drop.includes(s)) frames.push(encodeWuf2(id, s, total, sr, pcm.subarray(s * 1024, (s + 1) * 1024)));
    const meta = { id, type: 'voice', dur_ms: durMs, sr, chunks: total, ts: nowSec(), show_at: 0 };
    if (order === 'shuffled') frames = frames.sort(() => Math.random() - 0.5);
    if (order !== 'chunks-first') this.pub('inbox/from-pet', meta);
    frames.forEach((f) => this.pub('voice/from-pet', f));
    if (order === 'chunks-first') this.pub('inbox/from-pet', meta);
    if (!silent) this.fire('voice_sent', { id, dur_ms: durMs });
    return { id, total, samples: n };
  }

  async stop() {
    clearInterval(this.hb);
    await new Promise((r) => this.c.end(true, r));
  }
}
