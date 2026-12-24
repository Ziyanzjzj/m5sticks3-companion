// Zero-dependency Cloudflare Worker for iOS/Android Native PWA Web Push (RFC 8291 + RFC 8292).
// Bindings required:
//   KV Namespace: SUBS
//   Secrets / Env Vars:
//     VAPID_PUBLIC_KEY   (base64url uncompressed 65-byte P-256 public key)
//     VAPID_PRIVATE_JWK  (JSON string of P-256 ECDSA private JWK)
//     VAPID_SUBJECT      (e.g. "mailto:push@ziyanzjzj.github.io")
//     PUSH_SECRET        (shared random secret in ?secret=...)

const te = new TextEncoder();

export function b64uEncode(bytes) {
  const arr = bytes instanceof Uint8Array ? bytes : new Uint8Array(bytes);
  let bin = '';
  for (let i = 0; i < arr.length; i++) bin += String.fromCharCode(arr[i]);
  return btoa(bin).replace(/\+/g, '-').replace(/\//g, '_').replace(/=+$/, '');
}

export function b64uDecode(str) {
  const s = String(str || '').replace(/-/g, '+').replace(/_/g, '/');
  const pad = s + '='.repeat((4 - (s.length % 4)) % 4);
  const bin = atob(pad);
  const out = new Uint8Array(bin.length);
  for (let i = 0; i < bin.length; i++) out[i] = bin.charCodeAt(i);
  return out;
}

function concat(...arrays) {
  const total = arrays.reduce((n, a) => n + a.length, 0);
  const out = new Uint8Array(total);
  let off = 0;
  for (const a of arrays) { out.set(a, off); off += a.length; }
  return out;
}

async function hmacSha256(keyBytes, data) {
  const k = await crypto.subtle.importKey('raw', keyBytes, { name: 'HMAC', hash: 'SHA-256' }, false, ['sign']);
  return new Uint8Array(await crypto.subtle.sign('HMAC', k, data));
}

// RFC 8291 (aes128gcm) payload encryption using built-in Web Crypto.
export async function encryptWebPush(payloadBytes, uaPublicB64, authSecretB64) {
  const uaPublic = b64uDecode(uaPublicB64);
  const authSecret = b64uDecode(authSecretB64);
  if (uaPublic.length !== 65 || uaPublic[0] !== 0x04) throw new Error('Invalid p256dh key');
  if (authSecret.length !== 16) throw new Error('Invalid auth secret');

  // 1. Ephemeral P-256 ECDH keypair + 16-byte random salt
  const asKeys = await crypto.subtle.generateKey({ name: 'ECDH', namedCurve: 'P-256' }, true, ['deriveBits']);
  const asPublic = new Uint8Array(await crypto.subtle.exportKey('raw', asKeys.publicKey));
  const uaKey = await crypto.subtle.importKey('raw', uaPublic, { name: 'ECDH', namedCurve: 'P-256' }, false, []);
  const ecdhSecret = new Uint8Array(await crypto.subtle.deriveBits({ name: 'ECDH', public: uaKey }, asKeys.privateKey, 256));
  const salt = crypto.getRandomValues(new Uint8Array(16));

  // 2. IKM = HKDF(salt=authSecret, ikm=ecdhSecret, info="WebPush: info\0" || uaPublic || asPublic, L=32)
  const prkKey = await hmacSha256(authSecret, ecdhSecret);
  const keyInfo = concat(te.encode('WebPush: info\0'), uaPublic, asPublic, new Uint8Array([1]));
  const ikm = await hmacSha256(prkKey, keyInfo);

  // 3. CEK (16 B) & NONCE (12 B) from HKDF(salt=salt, ikm=ikm)
  const prk = await hmacSha256(salt, ikm);
  const cek = (await hmacSha256(prk, concat(te.encode('Content-Encoding: aes128gcm\0'), new Uint8Array([1])))).slice(0, 16);
  const nonce = (await hmacSha256(prk, concat(te.encode('Content-Encoding: nonce\0'), new Uint8Array([1])))).slice(0, 12);

  // 4. AES-128-GCM encrypt (plaintext || 0x02 final-record delimiter)
  const aesKey = await crypto.subtle.importKey('raw', cek, { name: 'AES-GCM' }, false, ['encrypt']);
  const padded = concat(payloadBytes, new Uint8Array([2]));
  const ciphertext = new Uint8Array(await crypto.subtle.encrypt({ name: 'AES-GCM', iv: nonce }, aesKey, padded));

  // 5. RFC 8188 header: salt(16) || rs(4 BE = 4096) || idlen(1 = 65) || asPublic(65)
  const rs = new Uint8Array([0x00, 0x00, 0x10, 0x00]);
  const header = concat(salt, rs, new Uint8Array([asPublic.length]), asPublic);
  return concat(header, ciphertext);
}

// RFC 8292 VAPID ES256 Authorization header.
export async function buildVapidAuth(endpoint, vapidPublicB64, vapidPrivateJwk, subject) {
  const aud = new URL(endpoint).origin;
  const exp = Math.floor(Date.now() / 1000) + 12 * 3600;
  const header = b64uEncode(te.encode(JSON.stringify({ typ: 'JWT', alg: 'ES256' })));
  const claims = b64uEncode(te.encode(JSON.stringify({ aud, exp, sub: subject || 'mailto:push@ziyanzjzj.github.io' })));
  const unsigned = `${header}.${claims}`;
  const jwk = typeof vapidPrivateJwk === 'string' ? JSON.parse(vapidPrivateJwk) : vapidPrivateJwk;
  const privKey = await crypto.subtle.importKey('jwk', jwk, { name: 'ECDSA', namedCurve: 'P-256' }, false, ['sign']);
  const sig = new Uint8Array(await crypto.subtle.sign({ name: 'ECDSA', hash: 'SHA-256' }, privKey, te.encode(unsigned)));
  return `vapid t=${unsigned}.${b64uEncode(sig)}, k=${vapidPublicB64}`;
}

export async function sendWebPush(sub, payloadObj, env, fetchImpl = fetch) {
  const body = await encryptWebPush(te.encode(JSON.stringify(payloadObj)), sub.keys.p256dh, sub.keys.auth);
  const auth = await buildVapidAuth(sub.endpoint, env.VAPID_PUBLIC_KEY, env.VAPID_PRIVATE_JWK, env.VAPID_SUBJECT);
  const res = await fetchImpl(sub.endpoint, {
    method: 'POST',
    headers: {
      'Content-Type': 'application/octet-stream',
      'Content-Encoding': 'aes128gcm',
      'TTL': '86400',
      'Urgency': 'high',
      'Authorization': auth,
    },
    body,
  });
  return { status: res.status, ok: res.ok, gone: res.status === 404 || res.status === 410 };
}

const CORS = {
  'Access-Control-Allow-Origin': '*',
  'Access-Control-Allow-Methods': 'GET, POST, OPTIONS',
  'Access-Control-Allow-Headers': 'Content-Type',
};

function jsonRes(obj, status = 200) {
  return new Response(JSON.stringify(obj), {
    status,
    headers: { 'Content-Type': 'application/json; charset=utf-8', ...CORS },
  });
}

function validPetId(id) {
  return typeof id === 'string' && /^[A-Za-z0-9_-]{1,23}$/.test(id);
}

function checkSecret(url, env, body) {
  if (!env.PUSH_SECRET) return false;
  const got = url.searchParams.get('secret') || body?.secret || '';
  return got.length > 0 && got === env.PUSH_SECRET;
}

async function getSubs(env, petId) {
  const raw = await env.SUBS.get(`sub:${petId}`);
  if (!raw) return [];
  try {
    const arr = JSON.parse(raw);
    return Array.isArray(arr) ? arr : [];
  } catch {
    return [];
  }
}

export default {
  async fetch(request, env, _ctx, fetchImpl = fetch) {
    if (request.method === 'OPTIONS') return new Response(null, { status: 204, headers: CORS });
    const url = new URL(request.url);
    const path = url.pathname.replace(/\/+$/, '') || '/';

    if (request.method === 'GET' && path === '/') {
      return jsonRes({ ok: true, service: 'companion-webpush' });
    }

    if (request.method === 'GET' && path === '/vapid-public-key') {
      if (!env.VAPID_PUBLIC_KEY) return jsonRes({ error: 'VAPID_PUBLIC_KEY not configured' }, 500);
      return jsonRes({ publicKey: env.VAPID_PUBLIC_KEY });
    }

    if (request.method === 'POST' && path === '/subscribe') {
      let body;
      try { body = await request.json(); } catch { return jsonRes({ error: 'invalid json' }, 400); }
      if (!checkSecret(url, env, body)) return jsonRes({ error: 'forbidden' }, 403);
      const petId = validPetId(body?.petId) ? body.petId : 'puppy01';
      const sub = body?.subscription;
      if (!sub || typeof sub.endpoint !== 'string' || !/^https:\/\//.test(sub.endpoint) ||
          !sub.keys?.p256dh || !sub.keys?.auth) {
        return jsonRes({ error: 'invalid subscription' }, 400);
      }
      const list = (await getSubs(env, petId)).filter((s) => s.endpoint !== sub.endpoint);
      list.push({ endpoint: sub.endpoint, keys: { p256dh: sub.keys.p256dh, auth: sub.keys.auth }, ts: Date.now() });
      const trimmed = list.slice(-6); // keep up to 6 devices per petId
      await env.SUBS.put(`sub:${petId}`, JSON.stringify(trimmed));
      return jsonRes({ ok: true, count: trimmed.length });
    }

    if (request.method === 'POST' && path === '/unsubscribe') {
      let body;
      try { body = await request.json(); } catch { return jsonRes({ error: 'invalid json' }, 400); }
      if (!checkSecret(url, env, body)) return jsonRes({ error: 'forbidden' }, 403);
      const petId = validPetId(body?.petId) ? body.petId : 'puppy01';
      const endpoint = body?.endpoint;
      if (typeof endpoint !== 'string') return jsonRes({ error: 'missing endpoint' }, 400);
      const list = (await getSubs(env, petId)).filter((s) => s.endpoint !== endpoint);
      await env.SUBS.put(`sub:${petId}`, JSON.stringify(list));
      return jsonRes({ ok: true, count: list.length });
    }

    // Device webhook endpoint: POST /push/<petId>?secret=<PUSH_SECRET> (or /push?secret=...)
    if (request.method === 'POST' && (path === '/push' || path.startsWith('/push/'))) {
      let body;
      try { body = await request.json(); } catch { return jsonRes({ error: 'invalid json' }, 400); }
      if (!checkSecret(url, env, body)) return jsonRes({ error: 'forbidden' }, 403);
      const seg = path.startsWith('/push/') ? path.slice(6) : '';
      const petId = validPetId(seg) ? seg : (validPetId(body?.petId) ? body.petId : 'puppy01');
      const list = await getSubs(env, petId);
      if (!list.length) return jsonRes({ ok: true, sent: 0, note: 'no subscriptions' });

      const payload = {
        title: String(body?.title || '🐾 小分身').slice(0, 120),
        body: String(body?.body || '有新消息啦～').slice(0, 240),
        url: String(body?.url || './').slice(0, 240),
      };

      const results = await Promise.all(list.map(async (sub) => {
        try {
          return { sub, ...(await sendWebPush(sub, payload, env, fetchImpl)) };
        } catch (err) {
          return { sub, ok: false, gone: false, status: 0, err: String(err) };
        }
      }));

      const alive = results.filter((r) => !r.gone).map((r) => r.sub);
      if (alive.length !== list.length) {
        await env.SUBS.put(`sub:${petId}`, JSON.stringify(alive));
      }
      const sent = results.filter((r) => r.ok).length;
      return jsonRes({ ok: true, sent, failed: results.length - sent, pruned: list.length - alive.length });
    }

    return jsonRes({ error: 'not found' }, 404);
  },
};
