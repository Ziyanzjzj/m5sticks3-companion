// Pixel-art avatar species (super-sampled 1:1 native TFT pixels from tools/avatar/rebuild.py).
// Draws any of the 12 core::Anim animations directly at 1:1 native screen pixels; `t` ticks at ~30 FPS.

#include "../buddy_common.h"
#include "../core.h"
#include "avatar_frames.h"
#include <M5Unified.h>

extern M5Canvas g_buddy_canvas;

namespace avatar {

struct AnimDef { const AvatarAnim* a; uint8_t ticks; const uint8_t* seq; uint8_t n; };
// Gentle blink + daydream cadence for 3-frame idle; all 19 animations are 3 clean front-facing frames.
static const uint8_t IDLE_SEQ[] = {0, 0, 1, 0, 0, 2};

static const AnimDef DEFS[core::A_COUNT] = {
  {&AV_IDLE,      8, IDLE_SEQ, sizeof IDLE_SEQ},
  {&AV_WALK,      6, nullptr,  0},
  {&AV_HAPPY,     6, nullptr,  0},
  {&AV_SAD,       9, nullptr,  0},
  {&AV_SLEEP,    14, nullptr,  0},
  {&AV_ANGRY,     7, nullptr,  0},
  {&AV_EAT,       8, nullptr,  0},
  {&AV_WAG,       5, nullptr,  0},
  {&AV_SIT,      11, nullptr,  0},
  {&AV_HEADPHONE, 8, nullptr,  0},
  {&AV_CODING,    8, nullptr,  0},
  {&AV_PET,       9, nullptr,  0},
  {&AV_WORK,      8, nullptr,  0},
  {&AV_GAME,      6, nullptr,  0},
  {&AV_TIRED,     9, nullptr,  0},
  {&AV_MOVIE,     9, nullptr,  0},
  {&AV_WORKOUT,   6, nullptr,  0},
  {&AV_DRINK,     8, nullptr,  0},
  {&AV_HUG,       8, nullptr,  0},
  {&AV_DRIVE,     6, nullptr,  0},
  {&AV_HUNGRY,    8, nullptr,  0},
  {&AV_XMAS,      8, nullptr,  0},
};

// Draws 1:1 native PackBits-RLE frame bottom-centred on `baseline`; returns top y.
static int draw(const AvatarFrame& f, int baseline, int dx) {
  const int x0 = BUDDY_X_CENTER - f.w / 2 + dx;
  const int y0 = baseline - f.h;
  const uint8_t* p = f.rle;
  const uint8_t* end = p + f.rle_len;
  int x = 0, y = 0;

  while (p < end && y < f.h) {
    uint8_t hdr = *p++;
    if (hdr < 128) {
      int n = hdr + 1;
      for (int i = 0; i < n && p < end && y < f.h; i++) {
        uint8_t c = *p++;
        if (c != 255) g_buddy_canvas.drawPixel(x0 + x, y0 + y, AVATAR_PAL[c]);
        if (++x >= f.w) { x = 0; y++; }
      }
    } else {
      if (p >= end) break;
      int cnt = (hdr - 128) + 2;
      uint8_t c = *p++;
      while (cnt > 0 && y < f.h) {
        int seg = (x + cnt <= f.w) ? cnt : (f.w - x);
        if (c != 255) g_buddy_canvas.drawFastHLine(x0 + x, y0 + y, seg, AVATAR_PAL[c]);
        x += seg;
        cnt -= seg;
        if (x >= f.w) { x = 0; y++; }
      }
    }
  }
  return y0;
}

int draw_anim(core::Anim a, uint32_t t, int baseline, int dx) {
  if (a >= core::A_COUNT) a = core::A_IDLE;
  const AnimDef& d = DEFS[a];
  uint32_t i = t / d.ticks;
  return draw(d.a->f[d.seq ? d.seq[i % d.n] : i % d.a->n], baseline, dx);
}

}  // namespace avatar
