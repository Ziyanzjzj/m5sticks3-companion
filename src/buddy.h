// Buddy (character + state machine) stub interface.
// Real implementation owned by Agent C. States follow docs/06-pet-dog-design.md.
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

void begin();
void tick();

State current_state();

// Set the visible state. ttl_ms == 0 means "stay until something else changes it".
// Non-zero ttl_ms means "auto-revert to IDLE after that many ms".
void set_state(State s, uint32_t ttl_ms = 0);

// Overlay a short text message on the buddy display for ttl_ms milliseconds.
void show_message(const char* text, uint32_t ttl_ms);

}  // namespace buddy
