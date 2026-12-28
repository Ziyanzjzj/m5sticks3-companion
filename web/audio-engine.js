// audio-engine.js — record a clip (mic -> mono int16 at any target rate) and play int16 clips.
//
// iOS Safari notes:
//   - Playback uses an HTML5 <audio> element with a WAV Blob URL (plus navigator.audioSession = 'playback')
//     so voice messages play loudly even when the iPhone side Silent Switch is ON and never get stuck
//     in Safari's 'interrupted' AudioContext state after backgrounding.
//   - Recording uses AudioContext (AudioWorklet preferred, ScriptProcessor fallback).
import { encodeWav } from './protocol.js';

export class AudioEngine {
  constructor() {
    this.ctx = null;
    this.stream = null;
    this._rec = null;      // { parts: Float32Array[], node, source }
    this._play = null;     // { el, url, resolve }
    this._audioEl = null;  // reused <audio> element (keeps iOS gesture unlock)
    this.level = 0;        // live mic peak 0..1 while recording
  }

  async ensureContext() {
    if (!this.ctx) {
      const Ctx = window.AudioContext || window.webkitAudioContext;
      if (!Ctx) throw new Error('浏览器不支持 Web Audio');
      this.ctx = new Ctx();
    }
    if (this.ctx.state !== 'running') await this.ctx.resume();
    return this.ctx;
  }

  get recording() { return !!this._rec; }

  async startRecording() {
    if (this._rec) return;
    await this.ensureContext();
    if (!this.stream) {
      this.stream = await navigator.mediaDevices.getUserMedia({
        audio: { channelCount: 1, echoCancellation: true, noiseSuppression: true, autoGainControl: true },
      });
    }
    const rec = { parts: [], source: this.ctx.createMediaStreamSource(this.stream), node: null, sink: null };
    const push = (f32) => {
      rec.parts.push(f32);
      let p = 0;
      for (let i = 0; i < f32.length; i += 8) p = Math.max(p, Math.abs(f32[i]));
      this.level = p;
    };
    const sink = this.ctx.createGain();
    sink.gain.value = 0;
    sink.connect(this.ctx.destination);
    rec.sink = sink;
    try {
      await this.ctx.audioWorklet.addModule(workletUrl());
      rec.node = new AudioWorkletNode(this.ctx, 'clip-capture');
      rec.node.port.onmessage = (e) => push(e.data);
    } catch {
      rec.node = this.ctx.createScriptProcessor(2048, 1, 1);
      rec.node.onaudioprocess = (e) => push(new Float32Array(e.inputBuffer.getChannelData(0)));
    }
    rec.source.connect(rec.node);
    rec.node.connect(sink);
    this._rec = rec;
  }

  /** Stop and return { pcm: Int16Array @ targetSr, durMs }, or null if not recording. */
  stopRecording(targetSr = 8000) {
    const rec = this._rec;
    if (!rec) return null;
    this._rec = null;
    for (const n of [rec.source, rec.node, rec.sink]) { try { n.disconnect(); } catch {} }
    // release the mic so the browser's recording indicator goes away; re-acquired next time
    this.stream?.getTracks().forEach((t) => t.stop());
    this.stream = null;
    const len = rec.parts.reduce((a, p) => a + p.length, 0);
    const flat = new Float32Array(len);
    let off = 0;
    for (const p of rec.parts) { flat.set(p, off); off += p.length; }
    const pcm = resampleToInt16(flat, this.ctx.sampleRate, targetSr);
    this.level = 0;
    return { pcm, durMs: Math.round((pcm.length / targetSr) * 1000) };
  }

  cancelRecording() { this.stopRecording(); }

  /** Play int16 PCM via HTML5 <audio> WAV Blob; resolves with { silent, peak } when finished or stopped. */
  play(int16, sr) {
    this.stop();
    if ('audioSession' in navigator) {
      try { navigator.audioSession.type = 'playback'; } catch {}
    }
    const { wav, peak, silent } = encodeWav(int16, sr || 16000);
    const url = URL.createObjectURL(new Blob([wav], { type: 'audio/wav' }));
    if (!this._audioEl) {
      this._audioEl = new Audio();
      this._audioEl.playsInline = true;
      this._audioEl.preload = 'auto';
    }
    const el = this._audioEl;
    el.src = url;
    el.volume = 1;
    return new Promise((resolve, reject) => {
      const done = (err) => {
        if (this._play && this._play.url === url) this._play = null;
        el.onended = null;
        el.onerror = null;
        try { URL.revokeObjectURL(url); } catch {}
        if (err) reject(err); else resolve({ silent, peak });
      };
      this._play = { el, url, done };
      el.onended = () => done();
      el.onerror = () => done(new Error('音频解码失败'));
      // Call el.play() synchronously inside the tap gesture for iOS Safari
      const p = el.play();
      if (p && typeof p.catch === 'function') p.catch((err) => done(err));
    });
  }

  stop() {
    if (!this._play) return;
    const { el, done } = this._play;
    this._play = null;
    try { el.pause(); el.currentTime = 0; } catch {}
    done();
  }
}

function resampleToInt16(f32, srcRate, dstRate) {
  const n = Math.floor((f32.length * dstRate) / srcRate);
  const out = new Int16Array(n);
  const ratio = srcRate / dstRate;
  for (let i = 0; i < n; i++) {
    // box-average over the source window (cheap anti-alias for 48k -> 8k)
    const a = Math.floor(i * ratio), b = Math.max(a + 1, Math.floor((i + 1) * ratio));
    let s = 0;
    for (let j = a; j < b && j < f32.length; j++) s += f32[j];
    s /= b - a;
    s = s > 1 ? 1 : s < -1 ? -1 : s;
    out[i] = s < 0 ? s * 0x8000 : s * 0x7fff;
  }
  return out;
}

let _wurl = null;
function workletUrl() {
  if (_wurl) return _wurl;
  const code = `registerProcessor('clip-capture', class extends AudioWorkletProcessor {
    process(inputs) { const c = inputs[0] && inputs[0][0]; if (c) this.port.postMessage(new Float32Array(c)); return true; }
  });`;
  _wurl = URL.createObjectURL(new Blob([code], { type: 'application/javascript' }));
  return _wurl;
}
