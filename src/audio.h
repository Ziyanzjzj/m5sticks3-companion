// Audio module stub interface. Real implementation owned by Agent B.
// Half-duplex: record OR play, never both at once (see docs/06 risks).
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

using ChunkCallback = std::function<void(const int16_t* /*pcm*/,
                                         size_t        /*n_samples*/)>;

void begin();
void tick();

Mode mode();

// --- recording (mic -> network) ---
void on_record_chunk(ChunkCallback cb);
void start_record_stream(uint16_t sample_rate = 16000);
void stop_record_stream();

// --- playback (network -> speaker) ---
// Enqueues a chunk of int16 mono PCM. Returns false if the queue is full
// or audio is not in a playable state.
bool enqueue_play(const int16_t* pcm,
                  size_t         n_samples,
                  uint16_t       sample_rate = 16000);
void stop_play();
bool is_playing();

// 0..255, but stay <= 191 on battery (docs/01-hardware).
void set_volume(uint8_t v);

}  // namespace audio
