// Buddy animation state + avatar drawing. See buddy.h.
#include "buddy.h"
#include "buddy_common.h"

#include <M5Unified.h>

extern M5Canvas g_buddy_canvas;
namespace avatar { int draw_anim(core::Anim a, uint32_t t, int baseline, int dx); }

namespace buddy {

namespace {
core::Anim g_base = core::A_IDLE, g_temp = core::A_IDLE, g_shown = core::A_IDLE;
uint32_t   g_temp_until = 0;
int        g_override = -1;
uint32_t   g_anim_start = 0;   // millis() when the shown anim changed
uint32_t   g_hearts_until = 0, g_hearts_start = 0;

const int BASELINE = 196;

void heart(int x, int y, int r, uint16_t c) {
  g_buddy_canvas.fillCircle(x - r, y, r, c);
  g_buddy_canvas.fillCircle(x + r, y, r, c);
  g_buddy_canvas.fillTriangle(x - 2 * r, y + 1, x + 2 * r, y + 1, x, y + 3 * r, c);
}
}  // namespace

void begin() {
  g_buddy_canvas.setColorDepth(16);
  g_buddy_canvas.setPsram(true);
  g_buddy_canvas.createSprite(BUDDY_CANVAS_W, BUDDY_CANVAS_H);
  g_buddy_canvas.setTextWrap(false);
  g_buddy_canvas.fillSprite(BUDDY_BG);
  g_buddy_canvas.pushSprite(0, 0);
}

void set_base(core::Anim a) { g_base = a; }
void play(core::Anim a, uint32_t ms) { g_temp = a; g_temp_until = millis() + (ms ? ms : 1); }
bool playing_temp() { return (int32_t)(g_temp_until - millis()) > 0; }
void stop_temp() { g_temp_until = millis(); }
void set_override(int a) { g_override = a; }
void hearts(uint32_t ms) { g_hearts_start = millis(); g_hearts_until = g_hearts_start + ms; }

core::Anim current() {
  if (g_override >= 0) return (core::Anim)g_override;
  if (playing_temp()) return g_temp;
  return g_base;
}

void draw_xmas_bg(uint32_t now) {
  // Soft twinkling gold stars in upper night sky + gentle snow ground hill
  static const uint8_t SX[8] = {14, 34, 62, 92, 118, 22, 78, 112};
  static const uint8_t SY[8] = {26, 40, 24, 34, 28, 56, 48, 58};
  for (int i = 0; i < 8; i++) {
    bool bright = ((now / 350 + i * 3) % 5) < 3;
    uint16_t col = bright ? 0xFFE8 : 0x6B45;  // warm gold / dim star
    g_buddy_canvas.drawPixel(SX[i], SY[i], col);
    if (bright && (i % 2 == 0)) {
      g_buddy_canvas.drawPixel(SX[i] - 1, SY[i], 0xAD55);
      g_buddy_canvas.drawPixel(SX[i] + 1, SY[i], 0xAD55);
      g_buddy_canvas.drawPixel(SX[i], SY[i] - 1, 0xAD55);
      g_buddy_canvas.drawPixel(SX[i], SY[i] + 1, 0xAD55);
    }
  }
  // Gentle snow drift at feet
  g_buddy_canvas.fillEllipse(BUDDY_X_CENTER, 214, 88, 22, 0xDF3F);  // soft icy snow
  g_buddy_canvas.fillEllipse(BUDDY_X_CENTER, 220, 88, 20, 0xFFFF);  // crisp white snow
}

void draw_xmas_snow(uint32_t now) {
  // 18 gentle falling snowflakes across the screen (zero allocation, deterministic)
  for (int i = 0; i < 18; i++) {
    uint32_t speed = 22 + (i % 4) * 9;  // px/s
    int y = 18 + (int)(((now * speed / 1000) + i * 37) % 204);
    int drift = ((int)((now / 240 + i * 5) % 12)) - 6;
    if (drift < 0) drift = -drift;
    int x = (i * 23 + (i % 3) * 7 + drift - 3 + 135) % 135;
    uint16_t col = (i % 3 == 0) ? 0xFFFF : 0xD71F;
    if (i % 4 == 0) g_buddy_canvas.fillRect(x, y, 2, 2, col);
    else g_buddy_canvas.drawPixel(x, y, col);
  }
}

int draw(uint32_t now) {
  core::Anim a = current();
  if (a != g_shown) { g_shown = a; g_anim_start = now; }
  uint32_t t = (now - g_anim_start) / 33;
  if (a == core::A_XMAS) draw_xmas_bg(now);
  int top = avatar::draw_anim(a, t, BASELINE, 0);
  if (a == core::A_XMAS) draw_xmas_snow(now);
  if ((int32_t)(g_hearts_until - now) > 0) {
    uint32_t e = now - g_hearts_start;
    for (int i = 0; i < 4; i++) {
      uint32_t p = (e + i * 350) % 1400;            // each heart rises for 1.4 s
      int x = BUDDY_X_CENTER + (i % 2 ? 28 : -30) + (i > 1 ? 10 : 0);
      int y = top + 30 - (int)(p * 50 / 1400);
      heart(x, y, p < 1000 ? 3 : 2, BUDDY_HEART);
    }
  }
  return top;
}

}  // namespace buddy
