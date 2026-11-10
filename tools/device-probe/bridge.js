// Serial <-> MQTT bridge for the `bridge` firmware env (pio run -e bridge).
// Holds the device's broker session (clientId pet-<PET_ID>, cleanSession=false,
// QoS1 downlink subs, LWT online="0") and tunnels frames over USB-CDC:
//   "\0PKT" | flags u8 (bit0 retain) | sfx_len u8 | sfx | len u16 LE | payload
// Device log lines are echoed to stdout with a [dev] prefix (or to a log fn).
// Usage: node bridge.js [/dev/ttyACM0]
const fs = require('fs');
const { execSync } = require('child_process');
const { connect, readSecrets } = require('./common');

const DOWN = ['presence', 'inbox/to-pet', 'voice/to-pet', 'receipt/to-pet', 'log/req', 'cmd'];

function start({ port = '/dev/ttyACM0', log = (l) => console.log('[dev] ' + l) } = {}) {
  execSync(`stty -F ${port} raw -echo -hupcl 115200`);
  const fd = fs.openSync(port, 'r+');
  const pid = readSecrets().petId;
  const { client, base } = connect({
    clientId: 'pet-' + pid, clean: false,
    will: { topic: `pet/${pid}/online`, payload: '0', retain: true, qos: 1 },
  });
  const out = [];
  let writing = false;
  const frame = (sfx, payload) => {
    const s = Buffer.from(sfx), p = Buffer.from(payload);
    const h = Buffer.alloc(7 + s.length);
    h.write('\0PKT', 0, 'latin1'); h[4] = s.length; s.copy(h, 5);
    h.writeUInt16LE(p.length, 5 + s.length);
    out.push(Buffer.concat([h, p]));
    pump();
  };
  const pump = () => {
    if (writing || !out.length) return;
    writing = true;
    const b = out.shift();
    fs.write(fd, b, 0, b.length, null, () => { setTimeout(() => { writing = false; pump(); }, 25); });
  };

  client.on('connect', () => {
    client.subscribe(DOWN.map((t) => base + t), { qos: 1 });
    frame('_hello', '');
  });
  client.on('message', (topic, payload) => {
    if (topic.startsWith(base)) frame(topic.slice(base.length), payload);
  });
  const tick = setInterval(() => frame('_time', String(Math.floor(Date.now() / 1000))), 3000);
  frame('_time', String(Math.floor(Date.now() / 1000)));

  // serial reader
  let buf = Buffer.alloc(0), text = '';
  const rd = fs.createReadStream(null, { fd, autoClose: false, highWaterMark: 4096 });
  rd.on('data', (d) => {
    buf = Buffer.concat([buf, d]);
    for (;;) {
      const m = buf.indexOf('\0PKT', 0, 'latin1');
      const textEnd = m < 0 ? Math.max(0, buf.length - 3) : m;
      if (textEnd) {
        text += buf.slice(0, textEnd).toString('utf8');
        buf = buf.slice(textEnd);
        let nl;
        while ((nl = text.indexOf('\n')) >= 0) { log(text.slice(0, nl).replace(/\r$/, '')); text = text.slice(nl + 1); }
      }
      if (m < 0 || buf.length < 6) break;
      const sl = buf[5];
      if (buf.length < 8 + sl) break;
      const len = buf.readUInt16LE(6 + sl);
      if (buf.length < 8 + sl + len) break;
      const retain = !!(buf[4] & 1);
      const sfx = buf.slice(6, 6 + sl).toString();
      const payload = buf.slice(8 + sl, 8 + sl + len);
      buf = buf.slice(8 + sl + len);
      if (client.connected) client.publish(base + sfx, payload, { retain, qos: 0 });
    }
  });
  const stop = () => new Promise((res) => {
    clearInterval(tick);
    client.publish(base + 'online', '0', { retain: true, qos: 1 }, () => client.end(false, {}, res));
    rd.destroy();
  });
  return { client, stop };
}

module.exports = { start };

if (require.main === module) {
  const b = start({ port: process.argv[2] || '/dev/ttyACM0' });
  process.on('SIGINT', async () => { await b.stop(); process.exit(0); });
}
