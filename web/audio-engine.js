// audio-engine.js
// Two responsibilities:
//   (1) record mic -> downsample to 16 kHz int16 mono -> emit chunks of 1024 samples
//       wrapped in a WUFF header for MQTT publish.
//   (2) accept incoming WUFF chunks -> decode int16 -> queue playback through
//       AudioContext using stitched AudioBufferSourceNodes (no clicks).
//
// iOS Safari notes:
//   - AudioContext must be resumed from a user gesture.
//   - We avoid relying on AudioContext sampleRate == 16000 (Safari forces 48000).
//     We always downsample in JS.
//   - We prefer AudioWorkletNode but fall back to ScriptProcessorNode on Safari
//     versions that don't fully support worklet w/ getUserMedia stream.

export const TARGET_SR = 16000;
export const CHUNK_SAMPLES = 1024; // ~64ms @ 16 kHz
export const WUFF_HEADER_LEN = 8;

// -------- header helpers --------
export function makeWuffHeader(sampleRate = TARGET_SR, channels = 1, bits = 16) {
  const h = new Uint8Array(WUFF_HEADER_LEN);
  h[0] = 0x57; // W
  h[1] = 0x55; // U
  h[2] = 0x46; // F
  h[3] = 0x46; // F
  h[4] = sampleRate & 0xff;
  h[5] = (sampleRate >> 8) & 0xff;
  h[6] = channels & 0xff;
  h[7] = bits & 0xff;
  return h;
}

export function parseWuffHeader(buf) {
  // buf: Uint8Array
  if (buf.length < WUFF_HEADER_LEN) return null;
  if (buf[0] !== 0x57 || buf[1] !== 0x55 || buf[2] !== 0x46 || buf[3] !== 0x46) {
    return null;
  }
  const sampleRate = buf[4] | (buf[5] << 8);
  const channels = buf[6];
  const bits = buf[7];
  return { sampleRate, channels, bits, dataOffset: WUFF_HEADER_LEN };
}

export function wrapChunkWithHeader(int16Samples, sampleRate = TARGET_SR) {
  const header = makeWuffHeader(sampleRate, 1, 16);
  const out = new Uint8Array(header.length + int16Samples.byteLength);
  out.set(header, 0);
  out.set(new Uint8Array(int16Samples.buffer, int16Samples.byteOffset, int16Samples.byteLength), header.length);
  return out;
}

// -------- AudioEngine --------
export class AudioEngine extends EventTarget {
  constructor() {
    super();
    this.ctx = null;
    this.stream = null;
    this.source = null;
    this.workletNode = null;
    this.scriptNode = null;          // fallback
    this._recBuffer = [];            // pending Float32 samples at ctx.sampleRate, mono
    this._recBufLen = 0;
    this._isRecording = false;
    this._micLevel = 0;
    this._spkLevel = 0;
    this._playQueue = [];            // {buffer: AudioBuffer, sampleRate}
    this._nextStartTime = 0;
    this._levelTimer = null;
  }

  /** Must be called from a user gesture (touch/click) on iOS. */
  async ensureContext() {
    if (!this.ctx) {
      const Ctx = window.AudioContext || window.webkitAudioContext;
      if (!Ctx) throw new Error('Web Audio 不支持');
      this.ctx = new Ctx({ latencyHint: 'interactive' });
    }
    if (this.ctx.state === 'suspended') {
      await this.ctx.resume();
    }
    if (!this._levelTimer) {
      this._levelTimer = setInterval(() => {
        this._emit('level', { mic: this._micLevel, spk: this._spkLevel });
        // decay
        this._micLevel *= 0.85;
        this._spkLevel *= 0.85;
      }, 60);
    }
    return this.ctx;
  }

  // ============ RECORDING ============

  async startRecording() {
    if (this._isRecording) return;
    await this.ensureContext();

    if (!this.stream) {
      try {
        this.stream = await navigator.mediaDevices.getUserMedia({
          audio: {
            channelCount: 1,
            echoCancellation: true,
            noiseSuppression: true,
            autoGainControl: true,
          },
        });
      } catch (e) {
        this._emit('error', e);
        throw e;
      }
    }

    this.source = this.ctx.createMediaStreamSource(this.stream);
    const srcRate = this.ctx.sampleRate;

    // Try AudioWorklet first
    let usingWorklet = false;
    if (this.ctx.audioWorklet) {
      try {
        await this.ctx.audioWorklet.addModule(workletUrl());
        this.workletNode = new AudioWorkletNode(this.ctx, 'wuff-capture');
        this.workletNode.port.onmessage = (ev) => {
          const data = ev.data;
          if (data && data.type === 'pcm') {
            this._pushFloat32(data.samples, srcRate);
          }
        };
        this.source.connect(this.workletNode);
        // worklet does not need to be connected to destination, but Safari sometimes
        // requires a connection for processing to run.
        const silentGain = this.ctx.createGain();
        silentGain.gain.value = 0;
        this.workletNode.connect(silentGain).connect(this.ctx.destination);
        usingWorklet = true;
      } catch (e) {
        console.warn('[audio] worklet failed, falling back to ScriptProcessor', e);
      }
    }

    if (!usingWorklet) {
      // ScriptProcessor fallback (deprecated but universally works)
      const bufSize = 2048;
      const node = this.ctx.createScriptProcessor(bufSize, 1, 1);
      node.onaudioprocess = (e) => {
        const input = e.inputBuffer.getChannelData(0);
        // Copy because the underlying buffer is reused.
        const copy = new Float32Array(input.length);
        copy.set(input);
        this._pushFloat32(copy, srcRate);
      };
      this.source.connect(node);
      // ScriptProcessor needs destination connection to fire onaudioprocess
      const silentGain = this.ctx.createGain();
      silentGain.gain.value = 0;
      node.connect(silentGain).connect(this.ctx.destination);
      this.scriptNode = node;
    }

    this._isRecording = true;
    this._emit('rec-state', true);
  }

  stopRecording() {
    if (!this._isRecording) return;
    this._isRecording = false;

    if (this.workletNode) {
      try { this.workletNode.disconnect(); } catch {}
      this.workletNode.port.onmessage = null;
      this.workletNode = null;
    }
    if (this.scriptNode) {
      try { this.scriptNode.disconnect(); } catch {}
      this.scriptNode.onaudioprocess = null;
      this.scriptNode = null;
    }
    if (this.source) {
      try { this.source.disconnect(); } catch {}
      this.source = null;
    }
    // Flush any remaining samples (drop partial chunk to keep aligned).
    this._recBuffer = [];
    this._recBufLen = 0;
    this._emit('rec-state', false);
  }

  releaseMic() {
    if (this.stream) {
      this.stream.getTracks().forEach((t) => t.stop());
      this.stream = null;
    }
  }

  /**
   * Push Float32 mono samples at srcRate. We accumulate enough so that after
   * downsampling we have CHUNK_SAMPLES @ 16 kHz, then emit a 'chunk' event
   * with a Uint8Array (WUFF header + int16 PCM).
   */
  _pushFloat32(float32, srcRate) {
    if (!this._isRecording) return;
    this._recBuffer.push(float32);
    this._recBufLen += float32.length;

    // We need (CHUNK_SAMPLES * srcRate / TARGET_SR) source samples to produce one chunk.
    const neededSrc = Math.ceil((CHUNK_SAMPLES * srcRate) / TARGET_SR);

    while (this._recBufLen >= neededSrc) {
      // Flatten neededSrc samples out of the queue.
      const slice = new Float32Array(neededSrc);
      let written = 0;
      while (written < neededSrc) {
        const head = this._recBuffer[0];
        const take = Math.min(head.length, neededSrc - written);
        slice.set(head.subarray(0, take), written);
        written += take;
        if (take === head.length) {
          this._recBuffer.shift();
        } else {
          this._recBuffer[0] = head.subarray(take);
        }
      }
      this._recBufLen -= neededSrc;

      // Compute level (peak) BEFORE downsample for visualization.
      let peak = 0;
      for (let i = 0; i < slice.length; i++) {
        const v = slice[i] < 0 ? -slice[i] : slice[i];
        if (v > peak) peak = v;
      }
      if (peak > this._micLevel) this._micLevel = peak;

      // Downsample to TARGET_SR using linear interpolation.
      const int16 = downsampleToInt16(slice, srcRate, TARGET_SR, CHUNK_SAMPLES);
      const framed = wrapChunkWithHeader(int16, TARGET_SR);
      this._emit('chunk', framed);
    }
  }

  // ============ PLAYBACK ============

  /**
   * Accept a Uint8Array containing one WUFF-headed chunk (or raw bytes from MQTT).
   * Queue for playback.
   */
  pushIncoming(bytes) {
    // bytes may be Buffer (mqtt.js) or Uint8Array
    if (!(bytes instanceof Uint8Array)) {
      try { bytes = new Uint8Array(bytes); } catch { return; }
    }
    const header = parseWuffHeader(bytes);
    let sampleRate = TARGET_SR;
    let dataOffset = 0;
    if (header) {
      sampleRate = header.sampleRate || TARGET_SR;
      dataOffset = header.dataOffset;
    } else {
      // No header — assume raw 16 kHz int16 PCM (forgiving fallback).
      dataOffset = 0;
    }
    const pcmBytes = bytes.subarray(dataOffset);
    if (pcmBytes.length < 2) return;
    // Make an aligned copy because byteOffset may be non-multiple-of-2.
    const aligned = new Uint8Array(pcmBytes.length & ~1);
    aligned.set(pcmBytes.subarray(0, aligned.length));
    const int16 = new Int16Array(aligned.buffer);
    this._enqueueInt16(int16, sampleRate);
  }

  async _enqueueInt16(int16, sampleRate) {
    await this.ensureContext();
    if (int16.length === 0) return;

    // Convert int16 -> float32 [-1, 1]
    const f32 = new Float32Array(int16.length);
    let peak = 0;
    for (let i = 0; i < int16.length; i++) {
      const v = int16[i] / 32768;
      f32[i] = v;
      const av = v < 0 ? -v : v;
      if (av > peak) peak = av;
    }
    if (peak > this._spkLevel) this._spkLevel = peak;

    const buffer = this.ctx.createBuffer(1, f32.length, sampleRate);
    buffer.getChannelData(0).set(f32);

    const src = this.ctx.createBufferSource();
    src.buffer = buffer;
    src.connect(this.ctx.destination);

    const now = this.ctx.currentTime;
    let startAt = this._nextStartTime;
    // If we've fallen behind (gap), restart from now+small offset.
    if (startAt < now + 0.02) startAt = now + 0.02;
    src.start(startAt);
    this._nextStartTime = startAt + buffer.duration;

    src.onended = () => {
      try { src.disconnect(); } catch {}
    };
  }

  _emit(name, detail) {
    this.dispatchEvent(new CustomEvent(name, { detail }));
  }
}

// ---- downsampling (linear interpolation) ----
function downsampleToInt16(float32, srcRate, dstRate, dstLen) {
  // float32 is approximately neededSrc long. We resample to dstLen samples.
  const out = new Int16Array(dstLen);
  if (srcRate === dstRate && float32.length >= dstLen) {
    for (let i = 0; i < dstLen; i++) {
      let s = float32[i];
      if (s > 1) s = 1; else if (s < -1) s = -1;
      out[i] = s < 0 ? s * 0x8000 : s * 0x7fff;
    }
    return out;
  }
  const ratio = (float32.length - 1) / (dstLen - 1 || 1);
  for (let i = 0; i < dstLen; i++) {
    const pos = i * ratio;
    const idx = Math.floor(pos);
    const frac = pos - idx;
    const a = float32[idx] || 0;
    const b = float32[Math.min(idx + 1, float32.length - 1)] || 0;
    let s = a + (b - a) * frac;
    if (s > 1) s = 1; else if (s < -1) s = -1;
    out[i] = s < 0 ? s * 0x8000 : s * 0x7fff;
  }
  return out;
}

// ---- AudioWorklet module (inlined Blob) ----
let _workletUrl = null;
function workletUrl() {
  if (_workletUrl) return _workletUrl;
  const code = `
    class WuffCapture extends AudioWorkletProcessor {
      constructor() {
        super();
        this._buf = [];
        this._len = 0;
        this._chunk = 2048; // emit ~2048 source samples per message
      }
      process(inputs) {
        const input = inputs[0];
        if (!input || !input[0]) return true;
        const ch = input[0];
        // copy because the underlying buffer is reused
        const cp = new Float32Array(ch.length);
        cp.set(ch);
        this._buf.push(cp);
        this._len += cp.length;
        if (this._len >= this._chunk) {
          const flat = new Float32Array(this._len);
          let off = 0;
          for (const c of this._buf) { flat.set(c, off); off += c.length; }
          this._buf = [];
          this._len = 0;
          this.port.postMessage({ type: 'pcm', samples: flat }, [flat.buffer]);
        }
        return true;
      }
    }
    registerProcessor('wuff-capture', WuffCapture);
  `;
  const blob = new Blob([code], { type: 'application/javascript' });
  _workletUrl = URL.createObjectURL(blob);
  return _workletUrl;
}
