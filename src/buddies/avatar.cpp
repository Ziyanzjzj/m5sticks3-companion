// Pixel-art avatar species (restored from avatar_choices sheet, see tools/avatar/).
// Draws any of the 12 core::Anim animations; `t` ticks at ~30 FPS.

#include "../buddy_common.h"
#include "../core.h"
#include "avatar_frames.h"
#include <M5Unified.h>

extern M5Canvas g_buddy_canvas;

namespace avatar {

struct AnimDef { const AvatarAnim* a; uint8_t ticks; const uint8_t* seq; uint8_t n; };
static const uint8_t IDLE_SEQ[] = {0, 0, 1, 0, 0, 2};
static const AnimDef DEFS[core::A_COUNT] = {
  {&AV_IDLE, 6, IDLE_SEQ, sizeof IDLE_SEQ},
  {&AV_WALK, 5, nullptr, 0},
  {&AV_HAPPY, 5, nullptr, 0},
  {&AV_SAD, 8, nullptr, 0},
  {&AV_SLEEP, 15, nullptr, 0},
  {&AV_ANGRY, 6, nullptr, 0},
  {&AV_EAT, 7, nullptr, 0},
  {&AV_WAG, 5, nullptr, 0},
  {&AV_SIT, 10, nullptr, 0},
  {&AV_HEADPHONE, 9, nullptr, 0},
  {&AV_CODING, 9, nullptr, 0},
  {&AV_PET, 12, nullptr, 0},
};

// One scale per animation (fixed point /256) so frames don't jump in size:
// 2x, or as large as fits the 135 px width for wide anims (PET, SLEEP).
static int scale_of(const AvatarAnim& a) {
  int w = 0;
  for (int i = 0; i < a.n; i++) if (a.f[i].w > w) w = a.f[i].w;
  int s = (BUDDY_CANVAS_W - 3) * 256 / w;
  return s > 512 ? 512 : s;
}

// Draws frame bottom-centred on `baseline`; returns top y.
static int draw(const AvatarFrame& f, int S, int baseline, int dx) {
  int w = f.w * S >> 8, h = f.h * S >> 8;
  int x0 = BUDDY_X_CENTER - w / 2 + dx, y0 = baseline - h;
  for (int y = 0; y < f.h; y++) {
    const uint8_t* row = f.px + y * f.w;
    int ya = y0 + (y * S >> 8), yb = y0 + ((y + 1) * S >> 8);
    for (int x = 0; x < f.w;) {
      uint8_t c = row[x];
      int run = 1;
      while (x + run < f.w && row[x + run] == c) run++;
      if (c != 255) {
        int xa = x0 + (x * S >> 8), xb = x0 + ((x + run) * S >> 8);
        g_buddy_canvas.fillRect(xa, ya, xb - xa, yb - ya, AVATAR_PAL[c]);
      }
      x += run;
    }
  }
  return y0;
}

int draw_anim(core::Anim a, uint32_t t, int baseline, int dx) {
  if (a >= core::A_COUNT) a = core::A_IDLE;
  static int scales[core::A_COUNT];
  const AnimDef& d = DEFS[a];
  if (!scales[a]) scales[a] = scale_of(*d.a);
  uint32_t i = t / d.ticks;
  return draw(d.a->f[d.seq ? d.seq[i % d.n] : i % d.a->n], scales[a], baseline, dx);
}

}  // namespace avatar
