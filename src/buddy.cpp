// Buddy animation state + avatar drawing. See buddy.h.
#include "app.h"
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

void draw_xmas_garland(uint32_t now) {
  // Festive twinkling fairy lights hanging across the top under the status bar
  static const uint16_t COLS[4] = {0xF8A4, 0xFFE0, 0x3F28, 0x5EFF};  // red, gold, green, ice-blue
  for (int x = 0; x < 135; x++) {
    int dip = ((x % 27) - 13);
    int y = 17 + (169 - dip * dip) / 48;
    g_buddy_canvas.drawPixel(x, y, 0x1B63);  // dark evergreen cord
  }
  for (int i = 0; i < 10; i++) {
    int x = 7 + i * 13;
    int dip = ((x % 27) - 13);
    int y = 19 + (169 - dip * dip) / 48;
    bool lit = ((now / 450 + i) % 2) == 0;
    uint16_t c = COLS[i % 4];
    if (lit) {
      g_buddy_canvas.fillCircle(x, y, 2, c);
      g_buddy_canvas.drawPixel(x, y, 0xFFFF);  // warm bright core
    } else {
      g_buddy_canvas.fillCircle(x, y, 1, c);
    }
  }
}

void draw_mini_tree(int cx, int by, uint32_t now) {
  // Cute pixel-art Christmas tree in background corner
  g_buddy_canvas.fillRect(cx - 2, by - 6, 5, 6, 0x6201);               // trunk
  g_buddy_canvas.fillTriangle(cx, by - 30, cx - 12, by - 6, cx + 12, by - 6, 0x1384);
  g_buddy_canvas.fillTriangle(cx, by - 36, cx - 9, by - 16, cx + 9, by - 16, 0x1C65);
  g_buddy_canvas.fillTriangle(cx, by - 42, cx - 6, by - 26, cx + 6, by - 26, 0x2526);
  // Twinkling gold star on top
  uint16_t sc = ((now / 350) % 2) ? 0xFFE0 : 0xFD20;
  g_buddy_canvas.fillRect(cx - 1, by - 45, 3, 3, sc);
  g_buddy_canvas.drawPixel(cx, by - 46, sc);
  // Ornaments
  g_buddy_canvas.fillCircle(cx - 4, by - 13, 1, 0xF8A4);
  g_buddy_canvas.fillCircle(cx + 4, by - 11, 1, 0xFFE0);
  g_buddy_canvas.fillCircle(cx + 2, by - 21, 1, 0xF8A4);
  g_buddy_canvas.fillCircle(cx - 2, by - 28, 1, 0x5EFF);
}

void draw_mini_gift(int x, int by) {
  // Cute red-and-gold wrapped present box
  g_buddy_canvas.fillRect(x, by - 12, 13, 12, 0xC8C4);
  g_buddy_canvas.drawRect(x, by - 12, 13, 12, 0x2104);
  g_buddy_canvas.fillRect(x + 5, by - 12, 3, 12, 0xFFE0);
  g_buddy_canvas.fillRect(x, by - 7, 13, 3, 0xFFE0);
  g_buddy_canvas.drawPixel(x + 4, by - 14, 0xFFE0);
  g_buddy_canvas.drawPixel(x + 5, by - 13, 0xFFE0);
  g_buddy_canvas.drawPixel(x + 7, by - 13, 0xFFE0);
  g_buddy_canvas.drawPixel(x + 8, by - 14, 0xFFE0);
}

void draw_santa_hat(int cx, int top_y) {
  // Cute pixel-art Santa hat perched cleanly between the white dog ears
  int y = top_y + 11;
  if (y < 26) y = 26;
  // Dark outline + red cap leaning slightly right
  g_buddy_canvas.fillTriangle(cx - 15, y, cx + 13, y, cx + 3, y - 16, 0x2104);
  g_buddy_canvas.fillTriangle(cx - 13, y - 1, cx + 11, y - 1, cx + 3, y - 14, 0xD8E4);
  // Drooping red tail to right
  g_buddy_canvas.fillTriangle(cx + 2, y - 14, cx + 10, y - 8, cx + 17, y - 4, 0xD8E4);
  // Fluffy white fur trim with dark border
  g_buddy_canvas.fillRoundRect(cx - 16, y - 3, 31, 7, 3, 0x2104);
  g_buddy_canvas.fillRoundRect(cx - 15, y - 2, 29, 5, 2, 0xFFFF);
  // White pom-pom ball
  g_buddy_canvas.fillCircle(cx + 18, y - 4, 4, 0x2104);
  g_buddy_canvas.fillCircle(cx + 18, y - 4, 3, 0xFFFF);
}

void draw_xmas_bg(uint32_t now, bool with_props) {
  // Soft twinkling gold stars in upper night sky + gentle snow ground hill
  static const uint8_t SX[8] = {14, 34, 62, 92, 118, 22, 78, 112};
  static const uint8_t SY[8] = {30, 44, 28, 38, 32, 60, 52, 62};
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
  draw_xmas_garland(now);
  // Gentle snow drift at feet
  g_buddy_canvas.fillEllipse(BUDDY_X_CENTER, 214, 88, 22, 0xDF3F);  // soft icy snow
  g_buddy_canvas.fillEllipse(BUDDY_X_CENTER, 220, 88, 20, 0xFFFF);  // crisp white snow
  if (with_props) {
    draw_mini_tree(16, 206, now);
    draw_mini_gift(112, 206);
  }
}

void draw_xmas_snow(uint32_t now) {
  // 20 gentle falling snowflakes across the screen (zero allocation, deterministic)
  for (int i = 0; i < 20; i++) {
    uint32_t speed = 20 + (i % 4) * 9;  // px/s
    int y = 20 + (int)(((now * speed / 1000) + i * 33) % 202);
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
  bool xmas = (a == core::A_XMAS) || (pet::xmas_skin() && a != core::A_SLEEP && !pet::asleep());
  if (xmas) draw_xmas_bg(now, a != core::A_XMAS);
  int top = avatar::draw_anim(a, t, BASELINE, 0);
  if (xmas && a != core::A_XMAS) draw_santa_hat(BUDDY_X_CENTER, top);
  if (xmas) draw_xmas_snow(now);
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
