// Shared geometry, palette, and drawing helpers for the buddy renderer.
//
// All drawing goes through a single PSRAM-backed M5Canvas owned by this
// translation unit. Species files (src/buddies/*.cpp) and buddy.cpp call
// the helpers below; only buddy.cpp's renderer flushes the canvas to the
// display each frame.
//
// Coordinate system (portrait, M5.Display.setRotation(0)):
//   x: 0 .. 134  (135 px wide; ASCII art 12*6 = 72 px fits comfortably)
//   y: 0  ..  15   — top status / message strip
//      16 .. 227   — buddy art (5 rows of 8 px = 40 px, vertically centered)
//      228.. 239   — bottom status strip (battery, connection)

#include "buddy_common.h"
#include <M5Unified.h>
#include <stdint.h>
#include <string.h>

// ──────────────── geometry ────────────────
// Portrait orientation on the M5StickS3 1.14" panel.
const int BUDDY_CANVAS_W = 135;
const int BUDDY_CANVAS_H = 240;
const int BUDDY_MSG_H    = 16;
const int BUDDY_STATUS_H = 12;
const int BUDDY_CHAR_W   = 6;     // default GFX 5x7 font, 1 px spacing
const int BUDDY_CHAR_H   = 8;
// Art block: 5 rows * 12 chars. Centered horizontally; centered vertically
// in the middle band (between top msg strip and bottom status strip).
const int BUDDY_X_CENTER = BUDDY_CANVAS_W / 2;                  // 120
const int BUDDY_Y_BASE   = BUDDY_MSG_H +
    ((BUDDY_CANVAS_H - BUDDY_MSG_H - BUDDY_STATUS_H) - (5 * BUDDY_CHAR_H)) / 2;
const int BUDDY_Y_OVERLAY = BUDDY_Y_BASE;  // particles drift around art top

// ──────────────── colors (RGB565) ────────────────
// Picked to read well on the dark background and match the PWA palette
// (bg 1a1a2e, primary e6a45c, accent ff6b9d).
const uint16_t BUDDY_BG     = 0x10C5;  // #1a1a2e
const uint16_t BUDDY_HEART  = 0xFB75;  // #ff6b9d
const uint16_t BUDDY_DIM    = 0x8410;  // mid grey
const uint16_t BUDDY_YEL    = 0xEF49;  // #e6a45c (the "golden retriever" hue)
const uint16_t BUDDY_WHITE  = 0xF79E;  // #f5f1e6 warm white
const uint16_t BUDDY_CYAN   = 0x6E1F;  // cool cyan for dizzy stars
const uint16_t BUDDY_GREEN  = 0x4665;  // soft green
const uint16_t BUDDY_PURPLE = 0x80B7;  // celebrate confetti
const uint16_t BUDDY_RED    = 0xE965;  // alerts
const uint16_t BUDDY_BLUE   = 0x35BF;  // info

// ──────────────── shared canvas ────────────────
// Defined here, declared extern in buddy.cpp. Owned by buddy.cpp's begin()
// which sets it up after M5.begin(). Species files just see helpers.
M5Canvas g_buddy_canvas(&M5.Display);

// Currently-active text color for ad-hoc drawing.
static uint16_t s_color = 0xFFFF;

void buddySetCursor(int x, int y) {
  g_buddy_canvas.setCursor(x, y);
}

void buddySetColor(uint16_t fg) {
  s_color = fg;
  g_buddy_canvas.setTextColor(fg);
}

void buddyPrint(const char* s) {
  if (s) g_buddy_canvas.print(s);
}

void buddyPrintLine(const char* line, int yPx, uint16_t color, int xOff) {
  if (!line) return;
  int w = (int)strlen(line) * BUDDY_CHAR_W;
  int x = BUDDY_X_CENTER - w / 2 + xOff;
  g_buddy_canvas.setTextColor(color);
  g_buddy_canvas.setCursor(x, yPx);
  g_buddy_canvas.print(line);
}

void buddyPrintSprite(const char* const* lines, uint8_t nLines, int yOffset,
                      uint16_t color, int xOff) {
  if (!lines) return;
  g_buddy_canvas.setTextColor(color);
  for (uint8_t i = 0; i < nLines; ++i) {
    int y = BUDDY_Y_BASE + yOffset + i * BUDDY_CHAR_H;
    const char* row = lines[i];
    if (!row) continue;
    int w = (int)strlen(row) * BUDDY_CHAR_W;
    int x = BUDDY_X_CENTER - w / 2 + xOff;
    g_buddy_canvas.setCursor(x, y);
    g_buddy_canvas.print(row);
  }
}
