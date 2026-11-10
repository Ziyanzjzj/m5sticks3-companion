// Audio module implementation for the M5StickS3 electronic pet dog.
//
// Half-duplex (Mic XOR Speaker) streaming recorder and player on top of
// M5Unified's M5.Mic / M5.Speaker. Chunks are 16-bit signed mono PCM at
// 16 kHz by default; 1024 samples per chunk = 64 ms = 32 KB/s on the wire.
//
// Threading:
//   * audio_task() runs on core 1 and is the only owner of M5.Mic /
//     M5.Speaker. It dispatches on `g_mode` each loop iteration.
//   * Public functions just update state under `g_mode_mux` and notify
//     the task via flags / queue. They never touch hardware directly.
//
// Memory:
//   * Record double-buffer (2 x CHUNK_SAMPLES * 2 bytes) lives in PSRAM.
//   * Playback chunks are copied into PSRAM at enqueue_play() time so the
//     caller can reuse its buffer (per audio.h contract).
//   * Queue size is bounded; full queue -> enqueue_play() returns false.
//
// Manual test on real hardware (no automated harness available):
//   1. Flash. After WiFi+MQTT come up, mode() should be MODE_IDLE and
//      neither Mic nor Speaker is drawing current.
//   2. From the phone PWA, hold the PTT button and speak. Each 1024-sample
//      chunk arrives over MQTT; main.cpp strips the WUFF header and calls
//      enqueue_play(). You should hear your voice from the speaker.
//   3. Press button A on the device. main.cpp calls start_record_stream();
//      each captured chunk fires the registered ChunkCallback (publishes
//      to audio/from-pet). Confirm in the PWA's incoming level meter.
//   4. While recording, send audio from the phone -- the second source
//      should be queued (or dropped, see below) until recording stops.
//
// Concurrency notes:
//   * If enqueue_play() arrives while MODE_RECORDING, we currently DROP
//     the playback chunk (return false). Rationale: a recording stream is
//     an explicit user action ("dog is listening to its owner"); we don't
//     pre-empt it. The phone-side UI shows the dog is in BUSY/listening
//     mode, so users naturally take turns. If we wanted "barge-in" we'd
//     have to abort the active mic, which is jarring.
//   * If start_record_stream() arrives while MODE_PLAYING, we drain the
//     play queue, stop the speaker, and switch to mic. This matches user
//     expectation: pressing the device's record button takes priority.

#include "audio.h"

#include <M5Unified.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <esp_heap_caps.h>
#include <atomic>

namespace audio {

namespace {

constexpr size_t   CHUNK_SAMPLES        = 1024;
constexpr uint16_t DEFAULT_SAMPLE_RATE  = 16000;
constexpr size_t   PLAY_QUEUE_DEPTH     = 8;
constexpr uint8_t  BATTERY_VOLUME_CAP   = 191;   // ~75% — see docs/03-audio.md
constexpr uint8_t  DEFAULT_VOLUME       = 150;

struct PlayChunk {
  int16_t* pcm;        // PSRAM-allocated; play task frees after playback
  size_t   n_samples;
  uint16_t sample_rate;
};

// State (all guarded by g_mode_mux, but most reads are atomic safe so we
// keep the lock scope minimal):
std::atomic<Mode>      g_mode{MODE_IDLE};
std::atomic<uint16_t>  g_record_sr{DEFAULT_SAMPLE_RATE};
std::atomic<bool>      g_record_should_stop{false};
std::atomic<bool>      g_play_should_stop{false};
std::atomic<uint8_t>   g_user_volume{DEFAULT_VOLUME};

ChunkCallback          g_chunk_cb;             // set under g_cb_mux
SemaphoreHandle_t      g_cb_mux   = nullptr;
SemaphoreHandle_t      g_mode_mux = nullptr;
QueueHandle_t          g_play_q   = nullptr;

// Record double buffer in PSRAM.
int16_t*               g_rec_buf[2] = {nullptr, nullptr};
uint8_t                g_rec_idx = 0;

TaskHandle_t           g_audio_task = nullptr;

// Playback buffers handed to the speaker but possibly still referenced.
constexpr int          kInflight = 4;
int16_t*               g_inflight[kInflight];
int                    g_nin = 0;

// --- helpers ---

uint8_t clamped_volume(uint8_t v) {
  // Battery (not charging) -> hard clamp; otherwise let the user go higher
  // but never above the natural 255.
  if (M5.Power.isCharging()) return v;
  return v < BATTERY_VOLUME_CAP ? v : BATTERY_VOLUME_CAP;
}

void apply_volume() {
  M5.Speaker.setVolume(clamped_volume(g_user_volume.load()));
}

void switch_to_idle_locked() {
  // Caller holds g_mode_mux.
  if (M5.Mic.isEnabled())     M5.Mic.end();
  if (M5.Speaker.isEnabled()) M5.Speaker.end();
  g_mode.store(MODE_IDLE);
}

void switch_to_record_locked(uint16_t sr) {
  if (M5.Speaker.isEnabled()) M5.Speaker.end();
  if (!M5.Mic.isEnabled())    M5.Mic.begin();
  g_record_sr.store(sr);
  g_mode.store(MODE_RECORDING);
}

void switch_to_play_locked() {
  if (M5.Mic.isEnabled())     M5.Mic.end();
  if (!M5.Speaker.isEnabled()) M5.Speaker.begin();
  apply_volume();
  g_mode.store(MODE_PLAYING);
}

// Free anything still sitting in the play queue. Used when stopping play
// or pre-empting it for a recording stream.
void drain_play_queue() {
  PlayChunk pc;
  while (xQueueReceive(g_play_q, &pc, 0) == pdTRUE) {
    if (pc.pcm) heap_caps_free(pc.pcm);
  }
}

void invoke_chunk_cb(const int16_t* pcm, size_t n) {
  xSemaphoreTake(g_cb_mux, portMAX_DELAY);
  ChunkCallback cb = g_chunk_cb;
  xSemaphoreGive(g_cb_mux);
  if (cb) cb(pcm, n);
}

// The single hardware-owning task. One iteration ~= one chunk of work.
void audio_task(void*) {
  for (;;) {
    Mode m = g_mode.load();

    if (m == MODE_RECORDING) {
      if (g_nin) {   // speaker was ended under us by start_record_stream()
        for (int i = 0; i < g_nin; i++) heap_caps_free(g_inflight[i]);
        g_nin = 0;
      }
      int16_t* dst = g_rec_buf[g_rec_idx];
      uint16_t sr  = g_record_sr.load();
      bool ok = M5.Mic.record(dst, CHUNK_SAMPLES, sr);
      // Honour stop requests promptly even if record() returned data.
      if (g_record_should_stop.load()) {
        xSemaphoreTake(g_mode_mux, portMAX_DELAY);
        switch_to_idle_locked();
        g_record_should_stop.store(false);
        xSemaphoreGive(g_mode_mux);
        continue;
      }
      if (ok) {
        invoke_chunk_cb(dst, CHUNK_SAMPLES);
        g_rec_idx ^= 1;            // flip double buffer
      } else {
        // Mic returned false (driver hiccup) — yield briefly and retry.
        vTaskDelay(pdMS_TO_TICKS(2));
      }
      continue;
    }

    if (m == MODE_PLAYING) {
      // Gapless: keep up to 2 chunks queued in the speaker channel; a buffer
      // is freed only once the channel no longer references it (+1 margin,
      // see Speaker_Class.hpp note on release timing).
      auto reap = [](bool all) {
        size_t busy = all ? 0 : M5.Speaker.isPlaying(0);
        while (g_nin > 0 && (all || g_nin > (int)busy + 1)) {
          heap_caps_free(g_inflight[0]);
          for (int i = 1; i < g_nin; i++) g_inflight[i - 1] = g_inflight[i];
          g_nin--;
        }
      };
      if (g_play_should_stop.load()) {
        M5.Speaker.stop(0);
        reap(true);
        drain_play_queue();
        xSemaphoreTake(g_mode_mux, portMAX_DELAY);
        switch_to_idle_locked();
        g_play_should_stop.store(false);
        xSemaphoreGive(g_mode_mux);
        continue;
      }
      PlayChunk pc;
      if (xQueueReceive(g_play_q, &pc, pdMS_TO_TICKS(20)) != pdTRUE) {
        reap(false);
        if (!M5.Speaker.isPlaying()) {
          reap(true);
          xSemaphoreTake(g_mode_mux, portMAX_DELAY);
          if (uxQueueMessagesWaiting(g_play_q) == 0 && !M5.Speaker.isPlaying()) {
            switch_to_idle_locked();
          }
          xSemaphoreGive(g_mode_mux);
        }
        continue;
      }
      while (M5.Speaker.isPlaying(0) >= 2 && !g_play_should_stop.load()) {
        vTaskDelay(pdMS_TO_TICKS(2));
      }
      reap(false);
      if (g_nin >= kInflight) reap(true);   // should not happen; never leak
      M5.Speaker.playRaw(pc.pcm, pc.n_samples, pc.sample_rate,
                         false /*stereo*/, 1 /*repeat*/, 0 /*channel*/, false);
      g_inflight[g_nin++] = pc.pcm;
      continue;
    }

    // MODE_IDLE
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}

}  // namespace

// ========== public API ==========

void begin() {
  if (g_audio_task) return;             // idempotent

  g_cb_mux   = xSemaphoreCreateMutex();
  g_mode_mux = xSemaphoreCreateMutex();
  g_play_q   = xQueueCreate(PLAY_QUEUE_DEPTH, sizeof(PlayChunk));

  const size_t buf_bytes = CHUNK_SAMPLES * sizeof(int16_t);
  g_rec_buf[0] = (int16_t*)heap_caps_malloc(buf_bytes, MALLOC_CAP_SPIRAM);
  g_rec_buf[1] = (int16_t*)heap_caps_malloc(buf_bytes, MALLOC_CAP_SPIRAM);
  // Fallback if PSRAM allocation fails (shouldn't on M5StickS3's 8MB).
  if (!g_rec_buf[0]) g_rec_buf[0] = (int16_t*)malloc(buf_bytes);
  if (!g_rec_buf[1]) g_rec_buf[1] = (int16_t*)malloc(buf_bytes);

  // Start with both Mic and Speaker off to save power.
  M5.Mic.end();
  M5.Speaker.end();
  apply_volume();

  xTaskCreatePinnedToCore(audio_task, "audio", 4096, nullptr,
                          /*priority*/ 5, &g_audio_task, /*core*/ 1);
}

void tick() {
  // Hot path — keep it cheap. Battery state polled here so the volume
  // clamp updates if the user plugs/unplugs USB mid-session.
  static uint32_t last_volume_refresh_ms = 0;
  uint32_t now = millis();
  if (now - last_volume_refresh_ms > 1000) {
    last_volume_refresh_ms = now;
    if (M5.Speaker.isEnabled()) apply_volume();
  }
}

Mode mode() { return g_mode.load(); }

void on_record_chunk(ChunkCallback cb) {
  xSemaphoreTake(g_cb_mux, portMAX_DELAY);
  g_chunk_cb = cb;
  xSemaphoreGive(g_cb_mux);
}

void start_record_stream(uint16_t sample_rate) {
  xSemaphoreTake(g_mode_mux, portMAX_DELAY);
  Mode m = g_mode.load();
  if (m == MODE_RECORDING && g_record_sr.load() == sample_rate) {
    xSemaphoreGive(g_mode_mux);
    return;                              // already recording at same rate
  }
  if (m == MODE_PLAYING) {
    // Pre-empt playback; the record branch frees in-flight buffers.
    drain_play_queue();
    g_play_should_stop.store(false);
  }
  switch_to_record_locked(sample_rate);
  xSemaphoreGive(g_mode_mux);
}

void stop_record_stream() {
  if (g_mode.load() != MODE_RECORDING) return;
  // Let the task observe the flag and tear down cleanly; avoids racing
  // with an in-flight M5.Mic.record() call.
  g_record_should_stop.store(true);
}

bool enqueue_play(const int16_t* pcm, size_t n_samples, uint16_t sample_rate) {
  if (!pcm || n_samples == 0) return false;

  xSemaphoreTake(g_mode_mux, portMAX_DELAY);
  Mode m = g_mode.load();
  if (m == MODE_RECORDING) {
    // Don't pre-empt a recording stream; see file header note.
    xSemaphoreGive(g_mode_mux);
    return false;
  }

  // Copy the PCM into PSRAM so the caller can reuse its buffer.
  size_t bytes = n_samples * sizeof(int16_t);
  int16_t* copy = (int16_t*)heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM);
  if (!copy) copy = (int16_t*)malloc(bytes);
  if (!copy) {
    xSemaphoreGive(g_mode_mux);
    return false;
  }
  memcpy(copy, pcm, bytes);

  PlayChunk pc{copy, n_samples, sample_rate};
  if (xQueueSend(g_play_q, &pc, 0) != pdTRUE) {
    heap_caps_free(copy);
    xSemaphoreGive(g_mode_mux);
    return false;                        // queue full
  }

  if (m != MODE_PLAYING) {
    g_play_should_stop.store(false);
    switch_to_play_locked();
  }
  xSemaphoreGive(g_mode_mux);
  return true;
}

void stop_play() {
  if (g_mode.load() != MODE_PLAYING) return;
  g_play_should_stop.store(true);
}

bool is_playing() {
  return g_mode.load() == MODE_PLAYING ||
         uxQueueMessagesWaiting(g_play_q) > 0;
}

void beep(uint16_t freq, uint32_t ms) {
  xSemaphoreTake(g_mode_mux, portMAX_DELAY);
  if (g_mode.load() != MODE_RECORDING) {
    if (g_mode.load() != MODE_PLAYING) { g_play_should_stop.store(false); switch_to_play_locked(); }
    M5.Speaker.tone(freq, ms, 1);
  }
  xSemaphoreGive(g_mode_mux);
}

uint8_t volume() { return g_user_volume.load(); }

void set_volume(uint8_t v) {
  g_user_volume.store(v);
  if (M5.Speaker.isEnabled()) apply_volume();
}

}  // namespace audio
