// Pixel-art avatar species (restored from avatar_choices sheet, see
// tools/avatar/). Same 7 state functions as dog.cpp; `t` ticks at ~30 FPS.

#include "../buddy_common.h"
#include "avatar_frames.h"
#include <M5Unified.h>

extern M5Canvas g_buddy_canvas;

namespace avatar {

// 0.7x native frames shown at 2x ≈ 100 px tall; frames too wide for the
// 135 px portrait screen (with-pet, sleep) fall back to 1x.
// Feet sit on a baseline ~50 px below the art band's centre.
static const int BASELINE = (BUDDY_MSG_H + BUDDY_CANVAS_H - BUDDY_STATUS_H) / 2 + 50;

// Draw frame bottom-centered on BASELINE; merges same-colour runs per row.
static void draw(const AvatarFrame& f) {
  const int SCALE = f.w * 2 <= BUDDY_CANVAS_W ? 2 : 1;
  int x0 = BUDDY_X_CENTER - f.w * SCALE / 2;
  int y0 = BASELINE - f.h * SCALE;
  for (int y = 0; y < f.h; y++) {
    const uint8_t* row = f.px + y * f.w;
    for (int x = 0; x < f.w;) {
      uint8_t c = row[x];
      int run = 1;
      while (x + run < f.w && row[x + run] == c) run++;
      if (c != 255)
        g_buddy_canvas.fillRect(x0 + x * SCALE, y0 + y * SCALE, run * SCALE, SCALE, AVATAR_PAL[c]);
      x += run;
    }
  }
}

// ticksPerFrame: 5 ≈ 165 ms (sheet suggests 150–200 ms).
static void play(const AvatarAnim& a, uint32_t t, uint32_t ticksPerFrame,
                 const uint8_t* seq = nullptr, uint8_t n = 0) {
  uint32_t i = t / ticksPerFrame;
  draw(a.f[seq ? seq[i % n] : i % a.n]);
}

void doSleep(uint32_t t)     { play(AV_SLEEP, t, 15); }
void doIdle(uint32_t t)      { static const uint8_t S[] = {0,0,1,0,0,2}; play(AV_IDLE, t, 6, S, sizeof(S)); }
void doBusy(uint32_t t)      { play(AV_CODING, t, 9); }
void doAttention(uint32_t t) { play(AV_WALK, t, 5); }
void doCelebrate(uint32_t t) { play(AV_HAPPY, t, 5); }
void doDizzy(uint32_t t)     { play(AV_SAD, t, 5); }
void doHeart(uint32_t t)     { play(AV_PET, t, 12); }

}  // namespace avatar
