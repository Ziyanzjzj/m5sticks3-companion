// Unit test for worker/src/index.js: verifies RFC 8291 aes128gcm round-trip decryption,
// RFC 8292 VAPID ES256 JWT verification, and full Worker route + KV + 410 pruning logic.
import assert from 'node:assert/strict';
import worker, { b64uEncode, b64uDecode, encryptWebPush, buildVapidAuth } from './src/index.js';

const te = new TextEncoder();
const td = new TextDecoder();

async function hmacSha256(keyBytes, data) {
  const k = await crypto.subtle.importKey('raw', keyBytes, { name: 'HMAC', hash: 'SHA-256' }, false, ['sign']);
  return new Uint8Array(await crypto.subtle.sign('HMAC', k, data));
}

function concat(...arrays) {
  const out = new Uint8Array(arrays.reduce((n, a) => n + a.length, 0));
  let off = 0;
  for (const a of arrays) { out.set(a, off); off += a.length; }
  return out;
}

// Independent RFC 8291 decryptor (simulates iOS APNs / Safari browser)
async function decryptWebPush(body, uaPrivateKey, uaPublicRaw, authSecret) {
  const salt = body.slice(0, 16);
  const dv = new DataView(body.buffer, body.byteOffset, body.byteLength);
  const rs = dv.getUint32(16, false);
  assert.equal(rs, 4096);
  const idlen = body[20];
  assert.equal(idlen, 65);
  const asPublic = body.slice(21, 21 + idlen);
  const ciphertext = body.slice(21 + idlen);

  const asKey = await crypto.subtle.importKey('raw', asPublic, { name: 'ECDH', namedCurve: 'P-256' }, false, []);
  const ecdhSecret = new Uint8Array(await crypto.subtle.deriveBits({ name: 'ECDH', public: asKey }, uaPrivateKey, 256));

  const prkKey = await hmacSha256(authSecret, ecdhSecret);
  const keyInfo = concat(te.encode('WebPush: info\0'), uaPublicRaw, asPublic, new Uint8Array([1]));
  const ikm = await hmacSha256(prkKey, keyInfo);

  const prk = await hmacSha256(salt, ikm);
  const cek = (await hmacSha256(prk, concat(te.encode('Content-Encoding: aes128gcm\0'), new Uint8Array([1])))).slice(0, 16);
  const nonce = (await hmacSha256(prk, concat(te.encode('Content-Encoding: nonce\0'), new Uint8Array([1])))).slice(0, 12);

  const aesKey = await crypto.subtle.importKey('raw', cek, { name: 'AES-GCM' }, false, ['decrypt']);
  const plain = new Uint8Array(await crypto.subtle.decrypt({ name: 'AES-GCM', iv: nonce }, aesKey, ciphertext));
  assert.equal(plain[plain.length - 1], 0x02);
  return td.decode(plain.slice(0, -1));
}

// 1. Generate VAPID keypair + simulated iPhone subscription
const vapid = await crypto.subtle.generateKey({ name: 'ECDSA', namedCurve: 'P-256' }, true, ['sign', 'verify']);
const vapidPubB64 = b64uEncode(new Uint8Array(await crypto.subtle.exportKey('raw', vapid.publicKey)));
const vapidPrivJwk = JSON.stringify(await crypto.subtle.exportKey('jwk', vapid.privateKey));

const ua = await crypto.subtle.generateKey({ name: 'ECDH', namedCurve: 'P-256' }, true, ['deriveBits']);
const uaPubRaw = new Uint8Array(await crypto.subtle.exportKey('raw', ua.publicKey));
const authSecret = crypto.getRandomValues(new Uint8Array(16));
const sub = {
  endpoint: 'https://web.push.apple.com/QTestEndpoint123',
  keys: { p256dh: b64uEncode(uaPubRaw), auth: b64uEncode(authSecret) },
};

// 2. Verify RFC 8291 encryption round-trip
const sample = JSON.stringify({ title: '💗 她在想你了！', body: '点开小分身回应一下吧～', url: 'https://ziyanzjzj.github.io/m5sticks3-companion/' });
const encrypted = await encryptWebPush(te.encode(sample), sub.keys.p256dh, sub.keys.auth);
const decrypted = await decryptWebPush(encrypted, ua.privateKey, uaPubRaw, authSecret);
assert.equal(decrypted, sample);

// 3. Verify RFC 8292 VAPID JWT signature
const authHdr = await buildVapidAuth(sub.endpoint, vapidPubB64, vapidPrivJwk, 'mailto:push@ziyanzjzj.github.io');
const m = authHdr.match(/^vapid t=([^.]+)\.([^.]+)\.([^,]+), k=(.+)$/);
assert.ok(m);
assert.equal(m[4], vapidPubB64);
const claims = JSON.parse(td.decode(b64uDecode(m[2])));
assert.equal(claims.aud, 'https://web.push.apple.com');
assert.equal(claims.sub, 'mailto:push@ziyanzjzj.github.io');
const sigOk = await crypto.subtle.verify(
  { name: 'ECDSA', hash: 'SHA-256' },
  vapid.publicKey,
  b64uDecode(m[3]),
  te.encode(`${m[1]}.${m[2]}`),
);
assert.ok(sigOk);

// 4. End-to-end Worker router + KV + 410 pruning test
const kvMap = new Map();
const env = {
  VAPID_PUBLIC_KEY: vapidPubB64,
  VAPID_PRIVATE_JWK: vapidPrivJwk,
  VAPID_SUBJECT: 'mailto:push@ziyanzjzj.github.io',
  PUSH_SECRET: 's3cr3t-test-token',
  SUBS: {
    get: async (k) => kvMap.get(k) ?? null,
    put: async (k, v) => { kvMap.set(k, v); },
  },
};

let res = await worker.fetch(new Request('https://w.test/vapid-public-key'), env);
assert.equal(res.status, 200);
assert.equal((await res.json()).publicKey, vapidPubB64);

// Bad secret rejected
res = await worker.fetch(new Request('https://w.test/subscribe?secret=wrong', {
  method: 'POST', body: JSON.stringify({ petId: 'puppy01', subscription: sub }),
}), env);
assert.equal(res.status, 403);

// Subscribe valid + a dead second device
const deadSub = { endpoint: 'https://web.push.apple.com/DeadDevice', keys: sub.keys };
for (const s of [sub, deadSub]) {
  res = await worker.fetch(new Request('https://w.test/subscribe?secret=s3cr3t-test-token', {
    method: 'POST', body: JSON.stringify({ petId: 'puppy01', subscription: s }),
  }), env);
  assert.equal(res.status, 200);
}
assert.equal(JSON.parse(kvMap.get('sub:puppy01')).length, 2);

// Push from device: live gets 201, dead gets 410 and is pruned
const pushedBodies = [];
const mockFetch = async (endpoint, init) => {
  if (endpoint === deadSub.endpoint) return new Response('Gone', { status: 410 });
  assert.equal(init.headers['Content-Encoding'], 'aes128gcm');
  assert.ok(init.headers.Authorization.startsWith('vapid t='));
  const plain = await decryptWebPush(init.body, ua.privateKey, uaPubRaw, authSecret);
  pushedBodies.push(JSON.parse(plain));
  return new Response('', { status: 201 });
};

res = await worker.fetch(new Request('https://w.test/push/puppy01?secret=s3cr3t-test-token', {
  method: 'POST',
  body: JSON.stringify({ title: '🎙 小分身发来语音（2秒）', body: '点开小分身收听～', url: 'https://ziyanzjzj.github.io/m5sticks3-companion/' }),
}), env, {}, mockFetch);
const pushJson = await res.json();
assert.deepEqual(pushJson, { ok: true, sent: 1, failed: 1, pruned: 1 });
assert.equal(pushedBodies.length, 1);
assert.equal(pushedBodies[0].title, '🎙 小分身发来语音（2秒）');
assert.equal(JSON.parse(kvMap.get('sub:puppy01')).length, 1);

// Unsubscribe
res = await worker.fetch(new Request('https://w.test/unsubscribe?secret=s3cr3t-test-token', {
  method: 'POST', body: JSON.stringify({ petId: 'puppy01', endpoint: sub.endpoint }),
}), env);
assert.equal((await res.json()).count, 0);

console.log('worker: RFC 8291 + RFC 8292 + router OK');
