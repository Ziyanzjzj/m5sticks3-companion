// unit.mjs — quick asserts on web/protocol.js pure helpers (runs before the browser suite).
import assert from 'node:assert/strict';
import * as P from '../../web/protocol.js';

// WUF2 round trip + chunking
const pcm = Int16Array.from({ length: 2500 }, (_, i) => (i * 37) % 30000 - 15000);
const frames = P.chunkVoice('p_abc_1234', pcm, 8000);
assert.equal(frames.length, 3);
const dec = frames.map(P.decodeWuf2);
assert.deepEqual(dec.map((f) => [f.seq, f.total, f.sr, f.id, f.pcm.length]), [[0, 3, 8000, 'p_abc_1234', 1024], [1, 3, 8000, 'p_abc_1234', 1024], [2, 3, 8000, 'p_abc_1234', 452]]);
assert.equal(frames[0].length, 36 + 2048);

// assembly: complete, and missing middle / last chunk
const all = new Map(dec.map((f) => [f.seq, f.pcm]));
assert.deepEqual(Array.from(P.assembleVoice(all, 3).pcm), Array.from(pcm));
const holes = new Map([[0, dec[0].pcm], [2, dec[2].pcm]]);
const a = P.assembleVoice(holes, 3);
assert.ok(a.partial && a.pcm.length === 2500 && a.pcm.slice(1024, 2048).every((v) => v === 0));
assert.equal(P.assembleVoice(new Map([[0, dec[0].pcm]]), 3, 2500).pcm.length, 2500);

// ids
const id = P.makeId('p');
assert.match(id, /^p_[0-9a-z]+_[0-9a-z]{4}$/);
assert.ok(id.length <= 23);

// presence
const now = new Date(2026, 10, 10, 21, 30, 0);
const s = Math.floor(now / 1000);
assert.deepEqual(P.presenceFor('eat', undefined, now), { mode: 'sync', act: 'eat', label: '我在吃饭', since: s, until: s + 3600 });
assert.equal(P.presenceFor('work', undefined, now).until, 0);
assert.equal(P.presenceFor('sleep', undefined, now).until, Math.floor(new Date(2026, 10, 11, 8, 0, 0) / 1000));
assert.equal(P.presenceFor('hungry', 0, now).until, 0);
assert.equal(P.presenceFor('xmas', undefined, now).until, 0);
assert.equal(P.presenceFor('bogus', undefined, now).act, 'idle');
assert.deepEqual(P.presenceFor('free', undefined, now), { mode: 'free', since: s });
// all 19 acts (xmas + 18 daily) have unique animations (no duplicates)
const anims = P.ACTS.map((a) => a.anim);
assert.equal(P.ACTS.length, 19);
assert.equal(new Set(anims).size, 19);

// schedule labels
const at = (d, h, m = 0) => Math.floor(new Date(2026, 10, 10 + d, h, m) / 1000);
assert.equal(P.fmtSchedule(at(1, 8), now), '定时 · 明早 08:00');
assert.equal(P.fmtSchedule(at(0, 22, 15), now), '定时 · 今晚 22:15');
assert.equal(P.fmtSchedule(at(1, 15), now), '定时 · 明天下午 15:00');
assert.equal(P.fmtSchedule(at(5, 9), now), '定时 · 11月15日早上 09:00');

// grouping: consecutive merge, break on gap / type change
const ev = (seq, ts, type, data = {}) => ({ seq, ts, type, data });
const g = P.groupEvents([ev(1, 100, 'pat'), ev(2, 160, 'pat'), ev(3, 200, 'pat'), ev(4, 300, 'poke'), ev(5, 9000, 'poke')]);
assert.deepEqual(g.map((x) => [x.last.type, x.count]), [['poke', 1], ['poke', 1], ['pat', 3]]);
assert.equal(P.eventInfo('pat').text('她'), '她摸了摸你的头');
assert.equal(P.eventInfo('low_battery').text('她', { battery: 12 }), '设备电量偏低（12%）');
assert.equal(P.weekly([ev(1, Math.floor(now / 1000), 'low_battery', { battery: 12 }), ev(2, Math.floor(now / 1000), 'pat')], now).total, 1);

// config share hash round-trip
const cfgIn = { broker: 'wss://abc.s1.eu.hivemq.cloud:8884/mqtt', username: 'u1', password: 'p@ss!中文', petId: 'puppy01', who: '她' };
const tok = P.encodeCfgHash(cfgIn);
assert.deepEqual(P.decodeCfgHash('#cfg=' + tok), cfgIn);
assert.deepEqual(P.decodeCfgHash(tok), cfgIn);
assert.equal(P.decodeCfgHash('#cfg=bad!!!'), null);
assert.equal(P.decodeCfgHash('#cfg=' + P.encodeCfgHash({ broker: 'http://bad' })), null);

// worker push URL parser
assert.deepEqual(P.parseWorkerPushUrl('https://push.me.workers.dev/push/puppy01?secret=abc123'), {
  base: 'https://push.me.workers.dev',
  secret: 'abc123',
  petId: 'puppy01',
  pushUrl: 'https://push.me.workers.dev/push/puppy01?secret=abc123',
});
assert.equal(P.parseWorkerPushUrl('https://push.me.workers.dev/push?secret=abc123', 'pet9').petId, 'pet9');
assert.equal(P.parseWorkerPushUrl('https://push.me.workers.dev/push/puppy01'), null);
assert.equal(P.parseWorkerPushUrl('https://api.day.app/MyKey'), null);

// WAV encoder + gentle voice AGC + silence detection
const quiet = Int16Array.from([0, 200, -400, 300, -200]);
const w1 = P.encodeWav(quiet, 16000);
assert.equal(w1.silent, false);
assert.ok(w1.gain > 10 && w1.wav.length === 44 + quiet.length * 2);
assert.equal(String.fromCharCode(...w1.wav.slice(0, 4)), 'RIFF');
assert.equal(String.fromCharCode(...w1.wav.slice(8, 12)), 'WAVE');
assert.equal(new DataView(w1.wav.buffer).getUint32(24, true), 16000);
assert.equal(P.encodeWav(new Int16Array(100), 16000).silent, true);

console.log('unit: protocol.js OK');
