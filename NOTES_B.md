# Audio Module — Notes for Main Agent

Branch: `dev/B-audio`. Owner originally Agent B (got network-cut); main agent finished `audio.cpp` based on Agent B's `audio.h`.

## Files

- `src/audio.h` — interface and threading contract (unchanged from B's draft).
- `src/audio.cpp` — implementation (this commit).

## Design decisions

- **Single audio task** pinned to core 1. Owns `M5.Mic` and `M5.Speaker` exclusively. Public API only mutates atomic state + queue; the task observes and acts. This keeps the hardware ownership rule (Mic XOR Speaker) inside one place.
- **Double buffer** for record (2 × 1024 samples in PSRAM). `M5.Mic.record()` is blocking per chunk; we flip buffers between calls so the callback can publish chunk N while we capture chunk N+1.
- **enqueue_play() copies PCM** into PSRAM before returning, per `audio.h` contract ("caller buffer can be reused"). Play task frees after `Speaker.playRaw()` finishes.
- **Pre-emption policy**:
  - `enqueue_play()` while RECORDING → **drop** (return false). Rationale: a recording stream is an explicit user action; we don't barge in. UI side should reflect the BUSY state and not push audio while listening. See header comment for full reasoning.
  - `start_record_stream()` while PLAYING → drain play queue and switch. User pressed record on the device, they want to record now.
- **Volume clamp**: `M5.Power.isCharging()` polled by `tick()` once per second. On battery, volume capped at 191 (~75%) per docs/03-audio.md to avoid PMU brownout-reboot.
- **Idempotent `begin()`**: returns immediately if task already exists.

## Risks / TODO

1. **Not real-hardware tested.** Static reasoning only — main agent has no PlatformIO toolchain installed locally. The first time on real M5StickS3, watch for:
   - Pop noise on Mic↔Speaker switching (may need a brief mute or fade).
   - PSRAM allocation failure (extremely unlikely on N8R8, but the code falls back to `malloc()`).
   - `M5.Mic.record()` blocking semantics — if it busy-waits instead of yielding to FreeRTOS, the task will starve other core-1 work. If you see watchdog resets, add `vTaskDelay(1)` in the record path.
2. **No anti-howl / acoustic echo cancellation.** This is a half-duplex walkie-talkie. If the user mistakenly plays + records, they'll hear themselves loop. UI should enforce push-to-talk semantics.
3. **No AGC / noise gate.** The MEMS mic captures everything; quiet rooms will sound noisy. Consider a simple noise gate on the device side or in the phone PWA.
4. **enqueue_play drops on full queue.** PLAY_QUEUE_DEPTH=8 → up to ~512 ms of buffered audio. If the network spikes more than that, you'll get audible gaps. Increasing the queue trades latency for resilience.
5. **No metrics.** Doesn't track samples-dropped, queue-watermarks, etc. Add if you want a `status` field on the device telemetry.

## Integration hints for main agent

- `_stubs.cpp` (from Agent A) provides empty implementations of these same symbols. When merging into `main`, **delete `src/_stubs.cpp`** so the real symbols win at link time. Otherwise you'll get duplicate-symbol errors.
- `main.cpp` (from Agent A) already wires `audio::enqueue_play()` to the MQTT `audio/to-pet` handler. ✅ matches our contract.
- For the reverse direction (mic → MQTT), `main.cpp` does **not** yet register `audio::on_record_chunk()`. The right place is in `setup()` after `audio::begin()`:
  ```cpp
  audio::on_record_chunk([](const int16_t* pcm, size_t n) {
    // Build WUFF header + PCM, then net::publish(TOPIC_SUFFIX_AUDIO_FROM, ...).
  });
  ```
  Main agent: add this. (Agent A left this off because it depends on the chunk callback being defined — a clean delegation.)
- Currently nothing calls `audio::start_record_stream()`. A reasonable trigger: button-B press → start, release → stop, with a "push to talk" feel. That lives in `main.cpp` or in `buddy.cpp`'s button handling — main agent's call which file it goes in. My suggestion: `main.cpp` (audio is a primary device function, not a buddy concern).
