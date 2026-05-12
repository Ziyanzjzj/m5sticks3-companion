// mqtt-client.js
// Thin wrapper around mqtt.js (loaded via CDN as window.mqtt).
// Handles reconnect, status callbacks, topic helpers for the puppy contract.

const HEARTBEAT_OFFLINE_MS = 30_000; // > this with no /status => treat as offline

export class WuffMqtt extends EventTarget {
  constructor() {
    super();
    this.client = null;
    this.config = null;
    this._lastHeartbeat = 0;
    this._offlineTimer = null;
    this._wasOnline = false;
  }

  get isConnected() {
    return this.client && this.client.connected;
  }

  topic(suffix) {
    return `pet/${this.config.petId}/${suffix}`;
  }

  connect(config) {
    // config: { broker, username, password, petId }
    this.disconnect();
    this.config = config;

    if (!window.mqtt) {
      this._emit('error', new Error('mqtt.js 未加载，请检查网络'));
      return;
    }

    const opts = {
      clientId: 'wuff-web-' + Math.random().toString(16).slice(2, 10),
      username: config.username || undefined,
      password: config.password || undefined,
      clean: true,
      reconnectPeriod: 3000,
      connectTimeout: 10_000,
      keepalive: 30,
    };

    this._emit('status', 'connecting');

    let client;
    try {
      client = window.mqtt.connect(config.broker, opts);
    } catch (e) {
      this._emit('error', e);
      this._emit('status', 'error');
      return;
    }

    this.client = client;

    client.on('connect', () => {
      this._emit('status', 'connected');
      this._subscribeAll();
    });

    client.on('reconnect', () => {
      this._emit('status', 'connecting');
    });

    client.on('close', () => {
      this._emit('status', 'disconnected');
      this._markPetOffline();
    });

    client.on('error', (err) => {
      console.warn('[mqtt] error', err);
      this._emit('error', err);
    });

    client.on('message', (topic, payload) => {
      this._dispatch(topic, payload);
    });
  }

  _subscribeAll() {
    const subs = [
      this.topic('state'),
      this.topic('status'),
      this.topic('msg/from-pet'),
      this.topic('audio/from-pet'),
    ];
    this.client.subscribe(subs, { qos: 0 }, (err) => {
      if (err) console.warn('[mqtt] sub fail', err);
    });
  }

  _dispatch(topic, payload) {
    const suffix = topic.slice(`pet/${this.config.petId}/`.length);
    if (suffix === 'state') {
      const data = tryJson(payload);
      if (data) this._emit('state', data);
    } else if (suffix === 'status') {
      const data = tryJson(payload);
      if (data) {
        this._lastHeartbeat = Date.now();
        this._markPetOnline();
        this._emit('status-data', data);
      }
    } else if (suffix === 'msg/from-pet') {
      const text = bytesToText(payload);
      // try JSON {text, ts} or fallback to plain string
      let obj;
      try { obj = JSON.parse(text); } catch { obj = { text }; }
      this._emit('msg', { text: obj.text || text, ts: obj.ts || Date.now() });
    } else if (suffix === 'audio/from-pet') {
      // payload is Uint8Array (mqtt.js gives Buffer-like)
      this._emit('audio', payload);
    }
  }

  _markPetOnline() {
    if (!this._wasOnline) {
      this._wasOnline = true;
      this._emit('pet-online', true);
    }
    if (this._offlineTimer) clearTimeout(this._offlineTimer);
    this._offlineTimer = setTimeout(() => this._markPetOffline(), HEARTBEAT_OFFLINE_MS);
  }

  _markPetOffline() {
    if (this._wasOnline) {
      this._wasOnline = false;
      this._emit('pet-online', false);
    }
  }

  publishText(suffix, text, opts = {}) {
    if (!this.isConnected) return false;
    this.client.publish(this.topic(suffix), text, { qos: 0, ...opts });
    return true;
  }

  publishJson(suffix, obj, opts = {}) {
    return this.publishText(suffix, JSON.stringify(obj), opts);
  }

  publishBinary(suffix, bytes, opts = {}) {
    if (!this.isConnected) return false;
    // mqtt.js accepts Uint8Array directly in browser builds
    this.client.publish(this.topic(suffix), bytes, { qos: 0, ...opts });
    return true;
  }

  disconnect() {
    if (this.client) {
      try { this.client.end(true); } catch {}
      this.client = null;
    }
    if (this._offlineTimer) {
      clearTimeout(this._offlineTimer);
      this._offlineTimer = null;
    }
    this._wasOnline = false;
  }

  _emit(name, detail) {
    this.dispatchEvent(new CustomEvent(name, { detail }));
  }
}

function tryJson(buf) {
  try { return JSON.parse(bytesToText(buf)); } catch { return null; }
}

function bytesToText(buf) {
  if (typeof buf === 'string') return buf;
  if (buf instanceof Uint8Array) return new TextDecoder('utf-8').decode(buf);
  // mqtt.js Buffer polyfill: has .toString
  if (buf && typeof buf.toString === 'function') return buf.toString('utf-8');
  return '';
}
