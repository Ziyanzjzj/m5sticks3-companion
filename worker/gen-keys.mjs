#!/usr/bin/env node
// Generate fresh VAPID P-256 keys + PUSH_SECRET for the Cloudflare Worker.
// Usage: node worker/gen-keys.mjs

function b64u(buf) {
  return Buffer.from(buf).toString('base64').replace(/\+/g, '-').replace(/\//g, '_').replace(/=+$/, '');
}

const kp = await crypto.subtle.generateKey({ name: 'ECDSA', namedCurve: 'P-256' }, true, ['sign', 'verify']);
const pubRaw = new Uint8Array(await crypto.subtle.exportKey('raw', kp.publicKey));
const privJwk = await crypto.subtle.exportKey('jwk', kp.privateKey);
const secret = b64u(crypto.getRandomValues(new Uint8Array(18)));

console.log('=== 保存好以下 3 个值，部署到 Cloudflare Worker 的环境变量/Secret ===\n');
console.log('VAPID_PUBLIC_KEY=' + b64u(pubRaw));
console.log('VAPID_PRIVATE_JWK=' + JSON.stringify(privJwk));
console.log('PUSH_SECRET=' + secret);
console.log('\n部署完成后，你的推送地址格式为：');
console.log(`https://companion-webpush.<你的子域>.workers.dev/push/puppy01?secret=${secret}`);
