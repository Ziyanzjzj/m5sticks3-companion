// src/audio.h
// Audio module for the M5StickS3 electronic pet dog.
// Half-duplex (Mic XOR Speaker, ES8311 codec limitation) streaming recorder
// and playback. PCM int16, mono, default 16 kHz.
//
// Threading model:
//   - begin()/tick()/mode()/on_record_chunk()/start_record_stream()/
//     stop_record_stream()/enqueue_play()/stop_play()/is_playing()/
//     set_volume() are all callable from the Arduino main task.
//   - Internal record/play tasks run on FreeRTOS core 1.
//   - The ChunkCallback is invoked from the record task context. Keep it
//     short and non-blocking (push into a queue and return).
#pragma once

#include <stdint.h>
#include <stddef.h>
#include <functional>

namespace audio {

enum Mode {
  MODE_IDLE,
  MODE_RECORDING,
  MODE_PLAYING,
};

// Invoked from the record FreeRTOS task whenever a fresh chunk is captured.
// The pcm pointer is valid only for the duration of the callback (double
// buffered internally). Copy the data out (e.g. into an MQTT publish queue)
// before returning.
using ChunkCallback = std::function<void(const int16_t* pcm, size_t n_samples)>;

// One-time bring-up. Safe to call before WiFi / display init. After this
// call the module is in MODE_IDLE with both Mic and Speaker stopped.
void begin();

// Pump periodic state from the main loop. Non-blocking, returns within a
// few hundred microseconds. Currently used to drain housekeeping
// (e.g. battery state polling for volume clamp). Call at ~50 Hz.
void tick();

// Current half-duplex mode.
Mode mode();

// Register the per-chunk record callback. Pass nullptr to clear.
// May be called any time; takes effect on the next chunk.
void on_record_chunk(ChunkCallback cb);

// Begin streaming microphone capture. If a playback is active it is
// stopped first (half-duplex). No-op if already recording at the same
// rate. sample_rate must be one of 8000 / 16000 / 22050 / 32000 / 44100.
void start_record_stream(uint16_t sample_rate = 16000);

// Stop recording and return to MODE_IDLE. Safe to call when not recording.
void stop_record_stream();

// Queue a PCM chunk for playback. Returns false if the queue is full or
// the caller asked us to play while we were busy recording (caller should
// either stop_record_stream() first or back off). The chunk is copied
// internally before this returns, so the caller buffer can be reused.
bool enqueue_play(const int16_t* pcm, size_t n_samples,
                  uint16_t sample_rate = 16000);

// Drain and stop playback immediately. Frees any queued chunks.
void stop_play();

// True if Speaker.isPlaying() or there are queued chunks pending.
bool is_playing();

// Set speaker volume 0..255. Will be clamped to <=191 automatically when
// the device is on battery (M5.Power.isCharging() == false).
void set_volume(uint8_t v);
uint8_t volume();

// Short notification tone (M5.Speaker.tone on channel 1). No-op while recording.
void beep(uint16_t freq = 2000, uint32_t ms = 120);

}  // namespace audio
