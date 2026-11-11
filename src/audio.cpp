// Audio: half-duplex (Mic XOR Speaker, ES8311) recorder + player.
//
// Threading: audio_task (core 1) is the ONLY code that touches M5.Mic /
// M5.Speaker (begin/end/record/playRaw/tone/stop). Public functions just
// post requests (atomics + a play queue); the task applies them. This
// removes the main-task Speaker.end()/Mic.begin() vs playRaw race.
//
// Recording: M5.Mic.record() only *queues* a buffer (2 slots); the capture
// task fills it later and reports completion through the buffer-release
// callback. We keep two buffers in flight, hand the ChunkCallback only
// completed buffers (via g_rel_q), drop the first chunk (codec warm-up), and
// on stop wait for the in-flight buffers so the tail is not lost.
//
// Playback: gapless; up to 2 chunks queued in speaker channel 0, a buffer is
// freed once the channel no longer references it (+1 margin).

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

constexpr size_t   CHUNK_SAMPLES       = 1024;
constexpr size_t   PLAY_QUEUE_DEPTH    = 8;
constexpr uint8_t  BATTERY_VOLUME_CAP  = 191;
constexpr uint8_t  DEFAULT_VOLUME      = 150;
constexpr int      REC_BUFS            = 2;

struct PlayChunk { int16_t* pcm; size_t n_samples; uint16_t sample_rate; };

std::atomic<Mode>     g_mode{MODE_IDLE};      // written by audio_task only
std::atomic<bool>     g_want_rec{false};      // request: be recording
std::atomic<uint16_t> g_rec_sr{16000};
std::atomic<bool>     g_stop_play{false};
std::atomic<uint32_t> g_beep{0};              // freq<<16 | ms, 0 = none
std::atomic<uint8_t>  g_user_volume{DEFAULT_VOLUME};

ChunkCallback     g_chunk_cb;
SemaphoreHandle_t g_cb_mux = nullptr;
QueueHandle_t     g_play_q = nullptr;
QueueHandle_t     g_rel_q  = nullptr;         // completed record buffers
TaskHandle_t      g_task   = nullptr;

int16_t* g_rec_buf[REC_BUFS];
int      g_rec_pending = 0;
bool     g_rec_drop_first = false;

constexpr int kInflight = 4;
int16_t* g_inflight[kInflight];
int      g_nin = 0;

uint8_t clamped_volume(uint8_t v) {
  if (M5.Power.isCharging() == m5::Power_Class::is_charging) return v;
  return v < BATTERY_VOLUME_CAP ? v : BATTERY_VOLUME_CAP;
}

void on_buf_released(void*, void* data, size_t) {   // capture task context
  xQueueSend(g_rel_q, &data, 0);
}

void drain_play_queue() {
  PlayChunk pc;
  while (xQueueReceive(g_play_q, &pc, 0) == pdTRUE) heap_caps_free(pc.pcm);
}

void reap(bool all) {
  size_t busy = all ? 0 : M5.Speaker.isPlaying(0);
  while (g_nin > 0 && (all || g_nin > (int)busy + 1)) {
    heap_caps_free(g_inflight[0]);
    for (int i = 1; i < g_nin; i++) g_inflight[i - 1] = g_inflight[i];
    g_nin--;
  }
}

void speaker_off() {
  M5.Speaker.stop();
  M5.Speaker.end();
  reap(true);
}

void invoke_cb(const int16_t* pcm, size_t n) {
  xSemaphoreTake(g_cb_mux, portMAX_DELAY);
  ChunkCallback cb = g_chunk_cb;
  xSemaphoreGive(g_cb_mux);
  if (cb) cb(pcm, n);
}

// ---- recording ----
void rec_enter() {
  if (M5.Speaker.isEnabled()) speaker_off();
  drain_play_queue();
  g_stop_play = false;
  void* p;
  while (xQueueReceive(g_rel_q, &p, 0) == pdTRUE) {}
  M5.Mic.begin();
  g_rec_pending = 0;
  g_rec_drop_first = true;
  uint16_t sr = g_rec_sr.load();
  for (int i = 0; i < REC_BUFS; i++) {
    memset(g_rec_buf[i], 0, CHUNK_SAMPLES * 2);
    if (M5.Mic.record(g_rec_buf[i], CHUNK_SAMPLES, sr)) g_rec_pending++;
  }
  g_mode = MODE_RECORDING;
}

void rec_step() {
  static uint32_t stop_since = 0;
  void* p = nullptr;
  if (xQueueReceive(g_rel_q, &p, pdMS_TO_TICKS(40)) == pdTRUE) {
    g_rec_pending--;
    if (g_rec_drop_first) g_rec_drop_first = false;
    else invoke_cb((const int16_t*)p, CHUNK_SAMPLES);
    if (g_want_rec.load() && M5.Mic.record((int16_t*)p, CHUNK_SAMPLES, g_rec_sr.load()))
      g_rec_pending++;
  }
  if (g_want_rec.load()) { stop_since = 0; return; }
  // stopping: deliver what is still in flight (the tail), then release the mic
  if (!stop_since) stop_since = millis();
  if (g_rec_pending > 0 && millis() - stop_since < 400) return;
  M5.Mic.end();
  while (xQueueReceive(g_rel_q, &p, 0) == pdTRUE) {}
  stop_since = 0;
  g_mode = MODE_IDLE;
}

// ---- playback ----
void play_enter() {
  if (!M5.Speaker.isEnabled()) M5.Speaker.begin();
  M5.Speaker.setVolume(clamped_volume(g_user_volume.load()));
  g_mode = MODE_PLAYING;
}

void play_step() {
  if (g_stop_play.load()) {
    M5.Speaker.stop(0);
    reap(true);
    drain_play_queue();
    g_stop_play = false;
  }
  uint32_t b = g_beep.exchange(0);
  if (b) M5.Speaker.tone(b >> 16, b & 0xFFFF, 1);
  PlayChunk pc;
  if (xQueueReceive(g_play_q, &pc, pdMS_TO_TICKS(20)) != pdTRUE) {
    reap(false);
    if (!M5.Speaker.isPlaying() && !g_beep.load() && uxQueueMessagesWaiting(g_play_q) == 0) {
      speaker_off();
      g_mode = MODE_IDLE;
    }
    return;
  }
  while (M5.Speaker.isPlaying(0) >= 2 && !g_stop_play.load() && !g_want_rec.load())
    vTaskDelay(pdMS_TO_TICKS(2));
  reap(false);
  if (g_nin >= kInflight) { M5.Speaker.stop(0); reap(true); }   // never leak
  if (g_stop_play.load() || g_want_rec.load()) { heap_caps_free(pc.pcm); return; }
  M5.Speaker.playRaw(pc.pcm, pc.n_samples, pc.sample_rate, false, 1, 0, false);
  g_inflight[g_nin++] = pc.pcm;
}

void audio_task(void*) {
  for (;;) {
    Mode m = g_mode.load();
    if (g_want_rec.load() && m != MODE_RECORDING) { rec_enter(); continue; }
    if (m == MODE_RECORDING) { rec_step(); continue; }
    if (m == MODE_IDLE) {
      if (g_beep.load() || uxQueueMessagesWaiting(g_play_q)) { play_enter(); continue; }
      drain_play_queue();   // stale stop request etc.
      g_stop_play = false;
      vTaskDelay(pdMS_TO_TICKS(10));
      continue;
    }
    play_step();
  }
}

}  // namespace

// ========== public API (main task) ==========

void begin() {
  if (g_task) return;
  g_cb_mux = xSemaphoreCreateMutex();
  g_play_q = xQueueCreate(PLAY_QUEUE_DEPTH, sizeof(PlayChunk));
  g_rel_q  = xQueueCreate(8, sizeof(void*));
  for (int i = 0; i < REC_BUFS; i++) {
    g_rec_buf[i] = (int16_t*)heap_caps_malloc(CHUNK_SAMPLES * 2, MALLOC_CAP_SPIRAM);
    if (!g_rec_buf[i]) g_rec_buf[i] = (int16_t*)malloc(CHUNK_SAMPLES * 2);
  }
  M5.Mic.end();
  M5.Speaker.end();
  M5.Mic.setBufferReleaseCallback(nullptr, on_buf_released);   // only while ended
  xTaskCreatePinnedToCore(audio_task, "audio", 4096, nullptr, 5, &g_task, 1);
}

void tick() {
  // Volume clamp follows USB plug state; setVolume is a plain register poke
  // in M5Unified (no begin/end), safe from here.
  static uint32_t last = 0;
  uint32_t now = millis();
  if (now - last > 1000) {
    last = now;
    if (g_mode.load() == MODE_PLAYING) M5.Speaker.setVolume(clamped_volume(g_user_volume.load()));
  }
}

Mode mode() { return g_mode.load(); }

void on_record_chunk(ChunkCallback cb) {
  xSemaphoreTake(g_cb_mux, portMAX_DELAY);
  g_chunk_cb = cb;
  xSemaphoreGive(g_cb_mux);
}

void start_record_stream(uint16_t sample_rate) {
  g_rec_sr = sample_rate;
  g_want_rec = true;
}

void stop_record_stream() { g_want_rec = false; }

bool recording_busy() { return g_want_rec.load() || g_mode.load() == MODE_RECORDING; }

bool enqueue_play(const int16_t* pcm, size_t n_samples, uint16_t sample_rate) {
  if (!pcm || !n_samples || recording_busy()) return false;
  size_t bytes = n_samples * 2;
  int16_t* copy = (int16_t*)heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM);
  if (!copy) return false;
  memcpy(copy, pcm, bytes);
  PlayChunk pc{copy, n_samples, sample_rate};
  if (xQueueSend(g_play_q, &pc, 0) != pdTRUE) { heap_caps_free(copy); return false; }
  return true;
}

void stop_play() { g_stop_play = true; }

bool is_playing() {
  return g_mode.load() == MODE_PLAYING || uxQueueMessagesWaiting(g_play_q) > 0;
}

void beep(uint16_t freq, uint32_t ms) {
  if (recording_busy()) return;
  g_beep = ((uint32_t)freq << 16) | (ms & 0xFFFF);
}

uint8_t volume() { return g_user_volume.load(); }

void set_volume(uint8_t v) { g_user_volume = v; }   // applied by tick()/play_enter()

}  // namespace audio
