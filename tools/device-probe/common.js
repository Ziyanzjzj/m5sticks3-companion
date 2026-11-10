// Shared helpers: read broker creds + PET_ID from src/secrets.h at runtime
// (never printed), connect to the real broker over mqtts — or, with
// PROBE_LOCAL=1, to an in-process aedes broker on 127.0.0.1:18830.
const fs = require('fs');
const path = require('path');
const mqtt = require('mqtt');

const LOCAL_PORT = 18830;

function readSecrets() {
  const file = path.join(__dirname, '..', '..', 'src', 'secrets.h');
  const src = fs.readFileSync(file, 'utf8');
  const get = (name) => {
    const m = src.match(new RegExp(`#define\\s+${name}\\s+("([^"]*)"|(\\d+))`));
    if (!m) throw new Error(`secrets.h: ${name} missing`);
    return m[2] !== undefined ? m[2] : Number(m[3]);
  };
  const s = { host: get('MQTT_HOST'), port: get('MQTT_PORT'), user: get('MQTT_USER'),
              pass: get('MQTT_PASS'), petId: get('PET_ID') };
  s.placeholder = s.user === 'your-mqtt-user' || s.host.startsWith('xxxxxxxx');
  return s;
}

function connect(opts = {}) {
  const s = readSecrets();
  const conn = process.env.PROBE_LOCAL
    ? { protocol: 'mqtt', host: '127.0.0.1', port: LOCAL_PORT }
    : { protocol: 'mqtts', host: s.host, port: s.port, username: s.user, password: s.pass };
  const client = mqtt.connect({ ...conn, reconnectPeriod: 2000, connectTimeout: 15000, ...opts });
  return { client, petId: s.petId, base: `pet/${s.petId}/` };
}

function startLocalBroker() {
  const { createBroker } = require('aedes');
  const broker = createBroker();
  const server = require('net').createServer(broker.handle);
  return new Promise((res) => server.listen(LOCAL_PORT, '127.0.0.1', () =>
    res({ stop: () => new Promise((r) => broker.close(() => server.close(() => r()))) })));
}

module.exports = { readSecrets, connect, startLocalBroker };
