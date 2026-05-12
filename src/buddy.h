// Buddy (character + state machine) public interface.
//
// Owned by Agent C (this worktree). Renders an ASCII dog character on
// M5.Display and exposes a small state machine driven by:
//   - external set_state() calls from net (MQTT commands)
//   - external show_message() calls from net (text overlays)
//   - internal IMU-derived events (shake -> DIZZY, face-down -> SLEEP)
//   - any button press wakes from SLEEP
//
// State numbering matches docs/06-pet-dog-design.md and the per-species
// state function index in src/buddies/dog.cpp.
#pragma once

#include <stdint.h>

namespace buddy {

enum State {
  SLEEP = 0,
  IDLE,
  BUSY,
  ATTENTION,
  CELEBRATE,
  DIZZY,
  HEART,
  STATE_COUNT,
};

// Initialise canvas, IMU, render IDLE pose. Call once from setup() after
// M5.begin() + setRotation().
void begin();

// Run one frame. Rate-limited to ~30 FPS internally; safe to call every
// loop() iteration.
void tick();

State current_state();

// Set the visible state. ttl_ms == 0 means "stay until something else
// changes it"; non-zero ttl_ms means "auto-revert to IDLE after that
// many ms".
void set_state(State s, uint32_t ttl_ms = 0);

// Overlay a short text message on the top of the buddy display for
// ttl_ms milliseconds. Longer-than-screen strings auto-scroll.
void show_message(const char* text, uint32_t ttl_ms);

}  // namespace buddy
