// Shared geometry, palette, and drawing helpers used by the buddy
// renderer (src/buddy.cpp) and by each species file (src/buddies/*.cpp).
//
// Coordinate system: the buddy draws into a 240x135 M5Canvas (landscape,
// matches M5.Display.setRotation(3) on the M5StickS3 ST7789 panel).
// Top 16 px is reserved for the show_message() overlay strip; bottom
// 12 px is reserved for a status bar. The character art occupies the
// middle ~107 px.
//
// Species files only call the helpers below -- they never see the
// underlying M5Canvas/M5GFX object. This keeps the species portable.
#pragma once

#include <stdint.h>

// ──────────────── shared geometry ────────────────
extern const int BUDDY_X_CENTER;   // horizontal center of art (pixels)
extern const int BUDDY_CANVAS_W;   // canvas width (240 in landscape)
extern const int BUDDY_CANVAS_H;   // canvas height (135 in landscape)
extern const int BUDDY_Y_BASE;     // y of the first art row (top-left)
extern const int BUDDY_Y_OVERLAY;  // y for particle/overlay glyphs
extern const int BUDDY_CHAR_W;     // 6 px (default GFX font, size 1)
extern const int BUDDY_CHAR_H;     // 8 px (default GFX font, size 1)
extern const int BUDDY_MSG_H;      // height of top message strip
extern const int BUDDY_STATUS_H;   // height of bottom status strip

// ──────────────── shared colors (RGB565) ────────────────
extern const uint16_t BUDDY_BG;
extern const uint16_t BUDDY_HEART;
extern const uint16_t BUDDY_DIM;
extern const uint16_t BUDDY_YEL;
extern const uint16_t BUDDY_WHITE;
extern const uint16_t BUDDY_CYAN;
extern const uint16_t BUDDY_GREEN;
extern const uint16_t BUDDY_PURPLE;
extern const uint16_t BUDDY_RED;
extern const uint16_t BUDDY_BLUE;

// Print one line centered around BUDDY_X_CENTER, optionally x-offset.
// Trailing/leading spaces in the padded art row stay in place so all
// rows line up vertically.
void buddyPrintLine(const char* line, int yPx, uint16_t color, int xOff = 0);

// Print an N-line sprite block. yOffset is added to BUDDY_Y_BASE for
// the top row; subsequent rows are placed BUDDY_CHAR_H apart.
void buddyPrintSprite(const char* const* lines, uint8_t nLines, int yOffset,
                      uint16_t color, int xOff = 0);

// Set the buddy canvas text cursor + color directly (used by species
// files for ad-hoc particle drawing like "Z", "*", confetti, etc.).
void buddySetCursor(int x, int y);
void buddySetColor(uint16_t fg);
void buddyPrint(const char* s);
