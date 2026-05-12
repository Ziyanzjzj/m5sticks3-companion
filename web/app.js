// app.js — main controller
import { WuffMqtt } from './mqtt-client.js';
import { AudioEngine } from './audio-engine.js';

const STORE_KEY = 'wuffpet.config.v1';

// ---- state model for emoji & label ----
const STATE_MAP = {
  idle:       { emoji: '🐶', cn: '发呆中…' },
  sleep:      { emoji: '😴', cn: '睡着了' },
  attention:  { emoji: '👀', cn: '抬头看你' },
  celebrate:  { emoji: '🎉', cn: '在庆祝!' },
  heart:      { emoji: '😍', cn: '想你了' },
  dizzy:      { emoji: '🥴', cn: '头晕晕' },
  busy:       { emoji: '🐕', cn: '正在忙…' },
};

const $ = (id) => document.getElementById(id);

const mqtt = new WuffMqtt();
const audio = new AudioEngine();

const ui = {
  pageConfig: $('page-config'),
  pageMain: $('page-main'),
  formConfig: $('form-config'),
  cfgBroker: $('cfg-broker'),
  cfgUsername: $('cfg-username'),
  cfgPassword: $('cfg-password'),
  cfgPetId: $('cfg-petid'),
  btnConfigCancel: $('btn-config-cancel'),
  btnSettings: $('btn-settings'),

  connDot: $('conn-dot'),
  connText: $('conn-text'),
  battery: $('battery'),
  rssi: $('rssi'),
  heartbeat: $('heartbeat'),
  offlineBanner: $('offline-banner'),

  dogEmoji: $('dog-emoji'),
  dogState: $('dog-state'),
  dogStateCn: $('dog-state-cn'),

  btnPtt: $('btn-ptt'),
  meterMic: $('meter-mic'),
  meterSpk: $('meter-spk'),
  voiceHint: $('voice-hint'),

  formMsg: $('form-msg'),
  msgInput: $('msg-input'),
  cmdBtns: document.querySelectorAll('.cmd-btn'),
  msgList: $('msg-list'),
};

let petOnline = false;
let lastHeartbeatTs = 0;
let audioUnlocked = false;
const msgHistory = []; // {text, ts}

// ============ config persistence ============
function loadConfig() {
  try {
    const raw = localStorage.getItem(STORE_KEY);
    if (!raw) return null;
    return JSON.parse(raw);
  } catch { return null; }
}

function saveConfig(cfg) {
  localStorage.setItem(STORE_KEY, JSON.stringify(cfg));
}

function showConfig(prefill) {
  if (prefill) {
    ui.cfgBroker.value = prefill.broker || '';
    ui.cfgUsername.value = prefill.username || '';
    ui.cfgPassword.value = prefill.password || '';
    ui.cfgPetId.value = prefill.petId || 'puppy01';
  }
  ui.pageConfig.hidden = false;
  ui.pageMain.hidden = true;
  // Cancel button only meaningful if we already have a saved config.
  ui.btnConfigCancel.hidden = !loadConfig();
}

function showMain() {
  ui.pageConfig.hidden = true;
  ui.pageMain.hidden = false;
}

// ============ status bar ============
function setConnStatus(s) {
  // s: 'connecting' | 'connected' | 'disconnected' | 'error'
  ui.connDot.className = 'dot ' + ({
    connecting: 'dot-connecting',
    connected: 'dot-ok',
    disconnected: 'dot-off',
    error: 'dot-err',
  }[s] || 'dot-off');
  ui.connText.textContent = ({
    connecting: '连接中…',
    connected: '已连接',
    disconnected: '未连接',
    error: '连接出错',
  }[s] || '未连接');
}

function updateHeartbeatDisplay() {
  if (!lastHeartbeatTs) {
    ui.heartbeat.textContent = '⏱ --';
    return;
  }
  const sec = Math.floor((Date.now() - lastHeartbeatTs) / 1000);
  if (sec < 60) ui.heartbeat.textContent = `⏱ ${sec}s 前`;
  else ui.heartbeat.textContent = `⏱ ${Math.floor(sec / 60)} 分钟前`;
}
setInterval(updateHeartbeatDisplay, 5000);

function setPetOnline(online) {
  petOnline = online;
  ui.offlineBanner.hidden = online;
  // disable voice & command buttons while offline
  ui.btnPtt.disabled = !online;
  ui.cmdBtns.forEach((b) => { b.disabled = !online; });
}

function setDogState(stateName) {
  const info = STATE_MAP[stateName] || { emoji: '🐶', cn: stateName || '?' };
  ui.dogEmoji.textContent = info.emoji;
  ui.dogState.textContent = stateName || 'unknown';
  ui.dogStateCn.textContent = info.cn;
  // small pop animation
  ui.dogEmoji.style.transform = 'scale(1.2)';
  setTimeout(() => { ui.dogEmoji.style.transform = ''; }, 200);
}

// ============ message history ============
function pushMsg(text, ts) {
  msgHistory.unshift({ text, ts: ts || Date.now() });
  if (msgHistory.length > 10) msgHistory.length = 10;
  renderMsgs();
}

function renderMsgs() {
  if (!msgHistory.length) {
    ui.msgList.innerHTML = '<li class="empty">还没收到狗狗的消息</li>';
    return;
  }
  ui.msgList.innerHTML = msgHistory.map((m) => {
    const d = new Date(m.ts);
    const time = `${pad(d.getHours())}:${pad(d.getMinutes())}:${pad(d.getSeconds())}`;
    return `<li>${escapeHtml(m.text)}<span class="time">${time}</span></li>`;
  }).join('');
}

function pad(n) { return n < 10 ? '0' + n : '' + n; }

function escapeHtml(s) {
  return String(s)
    .replace(/&/g, '&amp;')
    .replace(/</g, '&lt;')
    .replace(/>/g, '&gt;')
    .replace(/"/g, '&quot;');
}

// ============ MQTT events ============
mqtt.addEventListener('status', (e) => setConnStatus(e.detail));

mqtt.addEventListener('error', (e) => {
  console.warn('mqtt error', e.detail);
});

mqtt.addEventListener('state', (e) => {
  const d = e.detail || {};
  if (d.state) setDogState(d.state);
});

mqtt.addEventListener('status-data', (e) => {
  const d = e.detail || {};
  lastHeartbeatTs = Date.now();
  if (typeof d.battery === 'number') ui.battery.textContent = `🔋 ${d.battery}%`;
  if (typeof d.rssi === 'number') ui.rssi.textContent = `📶 ${d.rssi}dBm`;
  if (d.state) setDogState(d.state);
  updateHeartbeatDisplay();
});

mqtt.addEventListener('msg', (e) => {
  const { text, ts } = e.detail || {};
  if (text) pushMsg(text, ts);
});

mqtt.addEventListener('audio', (e) => {
  audio.pushIncoming(e.detail);
});

mqtt.addEventListener('pet-online', (e) => setPetOnline(!!e.detail));

// ============ Audio events ============
audio.addEventListener('level', (e) => {
  const { mic, spk } = e.detail || {};
  ui.meterMic.style.width = Math.min(100, Math.round((mic || 0) * 140)) + '%';
  ui.meterSpk.style.width = Math.min(100, Math.round((spk || 0) * 140)) + '%';
});

audio.addEventListener('chunk', (e) => {
  // e.detail is Uint8Array with WUFF header
  if (mqtt.isConnected && petOnline) {
    mqtt.publishBinary('audio/to-pet', e.detail);
  }
});

audio.addEventListener('error', (e) => {
  console.warn('audio error', e.detail);
  ui.voiceHint.textContent = '无法访问麦克风：' + (e.detail && e.detail.message ? e.detail.message : e.detail);
});

audio.addEventListener('rec-state', (e) => {
  if (e.detail) {
    ui.btnPtt.classList.add('active');
    ui.btnPtt.querySelector('.ptt-label').textContent = '录音中… 松开发送';
  } else {
    ui.btnPtt.classList.remove('active');
    ui.btnPtt.querySelector('.ptt-label').textContent = '按住说话';
  }
});

// ============ unlock audio on first user gesture ============
async function unlockAudio() {
  if (audioUnlocked) return;
  try {
    await audio.ensureContext();
    audioUnlocked = true;
    ui.voiceHint.textContent = '麦克风已就绪。按住按钮说话。';
  } catch (e) {
    ui.voiceHint.textContent = '音频上下文激活失败：' + e.message;
  }
}

['touchstart', 'click'].forEach((ev) => {
  document.addEventListener(ev, unlockAudio, { passive: true });
});

// ============ PTT (push-to-talk) ============
function bindPtt() {
  const btn = ui.btnPtt;
  let pressed = false;

  const start = async (e) => {
    if (e) e.preventDefault();
    if (pressed || btn.disabled) return;
    pressed = true;
    await unlockAudio();
    try {
      await audio.startRecording();
    } catch (err) {
      pressed = false;
      console.warn('start rec fail', err);
    }
  };

  const end = (e) => {
    if (e) e.preventDefault();
    if (!pressed) return;
    pressed = false;
    audio.stopRecording();
  };

  btn.addEventListener('touchstart', start, { passive: false });
  btn.addEventListener('touchend', end, { passive: false });
  btn.addEventListener('touchcancel', end, { passive: false });
  btn.addEventListener('mousedown', start);
  btn.addEventListener('mouseup', end);
  btn.addEventListener('mouseleave', end);
  // Safety: stop recording if window loses focus
  window.addEventListener('blur', end);
}

// ============ text & command sends ============
function bindCommands() {
  ui.formMsg.addEventListener('submit', (e) => {
    e.preventDefault();
    const text = ui.msgInput.value.trim();
    if (!text) return;
    if (!mqtt.isConnected) {
      alert('当前未连接 MQTT');
      return;
    }
    const ok = mqtt.publishJson('msg/to-pet', { text, ts: Date.now() }, { retain: true });
    if (ok) {
      ui.msgInput.value = '';
    }
  });

  ui.cmdBtns.forEach((btn) => {
    btn.addEventListener('click', () => {
      const cmd = btn.dataset.cmd;
      if (!cmd || !mqtt.isConnected) return;
      mqtt.publishJson('cmd', { cmd, ttl: 5000 });
    });
  });
}

// ============ settings button ============
ui.btnSettings.addEventListener('click', () => {
  const cfg = loadConfig();
  showConfig(cfg);
});

ui.btnConfigCancel.addEventListener('click', () => {
  const cfg = loadConfig();
  if (cfg) {
    showMain();
  }
});

// ============ config form ============
ui.formConfig.addEventListener('submit', (e) => {
  e.preventDefault();
  const cfg = {
    broker: ui.cfgBroker.value.trim(),
    username: ui.cfgUsername.value,
    password: ui.cfgPassword.value,
    petId: ui.cfgPetId.value.trim() || 'puppy01',
  };
  if (!cfg.broker.startsWith('ws://') && !cfg.broker.startsWith('wss://')) {
    alert('Broker 必须是 ws:// 或 wss:// 开头');
    return;
  }
  saveConfig(cfg);
  showMain();
  setConnStatus('connecting');
  mqtt.connect(cfg);
});

// ============ boot ============
function boot() {
  bindPtt();
  bindCommands();

  const cfg = loadConfig();
  if (cfg && cfg.broker) {
    showMain();
    setConnStatus('connecting');
    mqtt.connect(cfg);
  } else {
    showConfig(null);
  }
}

boot();
