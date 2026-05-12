// Empty implementations so the firmware skeleton links successfully while
// Agent B (audio) and Agent C (buddy / characters) work on their modules in
// their own worktrees.
//
// When their real implementations land (in src/audio.cpp, src/buddy.cpp and
// src/buddies/*.cpp), DELETE this file -- otherwise you'll get multiple-
// definition linker errors.
#include "audio.h"
#include "buddy.h"

// ---- audio stubs ----
namespace audio {
void begin() {}
void tick() {}
Mode mode() { return MODE_IDLE; }
void on_record_chunk(ChunkCallback) {}
void start_record_stream(uint16_t) {}
void stop_record_stream() {}
bool enqueue_play(const int16_t*, size_t, uint16_t) { return false; }
void stop_play() {}
bool is_playing() { return false; }
void set_volume(uint8_t) {}
}  // namespace audio

// ---- buddy stubs ----
namespace buddy {
void begin() {}
void tick() {}
State current_state() { return IDLE; }
void set_state(State, uint32_t) {}
void show_message(const char*, uint32_t) {}
}  // namespace buddy
