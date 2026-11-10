// Buddy: which avatar animation is showing, and drawing it (+ heart particles)
// into the shared g_buddy_canvas. Frame composition/pages live in ui.cpp.
//
// Effective animation priority: override (e.g. recording) > temporary play() > base.
#pragma once

#include <stdint.h>
#include "core.h"

namespace buddy {

void begin();                              // create the 135x240 canvas
void set_base(core::Anim a);               // presence / free-mode baseline
void play(core::Anim a, uint32_t ms);      // temporary, then back to base
bool playing_temp();
void stop_temp();
void set_override(int a);                  // -1 clears
core::Anim current();
void hearts(uint32_t ms);                  // floating hearts around the head
// Draw avatar at the standard position; returns the head's top y.
int draw(uint32_t now);

}  // namespace buddy
