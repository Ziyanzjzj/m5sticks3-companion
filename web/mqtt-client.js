// mqtt-client.js — thin wrapper over mqtt.js (window.mqtt, pinned CDN build in index.html).
// Events: 'conn' (detail: connecting|connected|disconnected|error), 'message' (detail: {suffix, payload, retained}).

const SUBS = ['online', 'status', 'presence', 'inbox/from-pet', 'voice/from-pet', 'receipt', 'event', 'log', 'mb/from/#'];

export class CompanionMqtt extends EventTarget {
  constructor() {
    super();
    this.client = null;
    this.config = null;
  }

  get connected() { return !!(this.client && this.client.connected); }

  topic(suffix) { return `pet/${this.config.petId}/${suffix}`; }

  connect(config) {
    this.disconnect();
    this.config = config;
    if (!window.mqtt) { this._emit('conn', 'error'); return; }
    this._emit('conn', 'connecting');
    const c = window.mqtt.connect(config.broker, {
      clientId: 'phone-' + config.petId + '-' + Math.random().toString(16).slice(2, 8),
      username: config.username || undefined,
      password: config.password || undefined,
      clean: true,
      reconnectPeriod: 3000,
      connectTimeout: 10000,
      keepalive: 30,
      queueQoSZero: false,
    });
    this.client = c;
    const prefix = `pet/${config.petId}/`;
    c.on('connect', () => {
      c.subscribe(SUBS.map((s) => prefix + s), { qos: 1 }, () => this._emit('conn', 'connected'));
    });
    c.on('reconnect', () => this._emit('conn', 'connecting'));
    c.on('close', () => this._emit('conn', 'disconnected'));
    c.on('error', (e) => { console.warn('[mqtt]', e); this._emit('conn', 'error'); });
    c.on('message', (topic, payload, packet) => {
      if (!topic.startsWith(prefix)) return;
      this._emit('message', { suffix: topic.slice(prefix.length), payload: new Uint8Array(payload), retained: !!packet.retain });
    });
  }

  // Resolves after PUBACK (QoS1); rejects when offline so callers can keep it queued.
  publish(suffix, payload, { retain = false, qos = 1 } = {}) {
    return new Promise((resolve, reject) => {
      if (!this.connected) return reject(new Error('offline'));
      const data = typeof payload === 'string' || payload instanceof Uint8Array ? payload : JSON.stringify(payload);
      this.client.publish(this.topic(suffix), data, { qos, retain }, (err) => (err ? reject(err) : resolve()));
    });
  }

  disconnect() {
    if (this.client) { try { this.client.end(true); } catch {} }
    this.client = null;
  }

  reconnectNow() {
    if (this.config) this.connect(this.config);
  }

  _emit(name, detail) { this.dispatchEvent(new CustomEvent(name, { detail })); }
}

export const text = (u8) => new TextDecoder().decode(u8);
export const json = (u8) => { try { return JSON.parse(text(u8)); } catch { return null; } };
