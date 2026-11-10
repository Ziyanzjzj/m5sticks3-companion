// Buddy state machine + renderer.
//
// Owns the M5Canvas (defined in buddy_common.cpp), drives the ASCII dog
// animation, and translates IMU + button signals into state changes.
//
// Render rate is capped at ~30 FPS. The species' animation functions take
// a monotonically-increasing `t` (one tick per frame) so they can index
// into their own pose sequences.

#include "buddy.h"
#include "buddy_common.h"

#include <M5Unified.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

// Canvas defined in buddy_common.cpp.
extern M5Canvas g_buddy_canvas;

// Per-species animation functions (src/buddies/avatar.cpp; dog.cpp is the ASCII alternative).
namespace avatar {  // species: swap to dog:: for the ASCII puppy
void doSleep(uint32_t t);
void doIdle(uint32_t t);
void doBusy(uint32_t t);
void doAttention(uint32_t t);
void doCelebrate(uint32_t t);
void doDizzy(uint32_t t);
void doHeart(uint32_t t);
}  // namespace avatar

namespace buddy {

namespace {

// ─── state ───
State        g_state          = IDLE;
uint32_t     g_state_entered  = 0;      // millis() at last set_state()
uint32_t     g_state_ttl      = 0;      // 0 = permanent
uint32_t     g_frame_counter  = 0;      // ticks since state entered

// ─── overlay message ───
char         g_msg[128]       = {0};
uint32_t     g_msg_entered    = 0;
uint32_t     g_msg_ttl        = 0;
int          g_msg_scroll_x   = 0;      // pixels scrolled to the left

// ─── render loop ───
uint32_t     g_last_render_ms = 0;
constexpr uint32_t FRAME_INTERVAL_MS = 33;   // ~30 FPS

// ─── IMU detectors ───
uint32_t     g_shake_started_ms    = 0;
uint32_t     g_facedown_started_ms = 0;
constexpr float SHAKE_G_THRESH       = 2.0f;
constexpr uint32_t SHAKE_HOLD_MS     = 200;
constexpr float FACEDOWN_Z_THRESH    = -0.8f;
constexpr uint32_t FACEDOWN_HOLD_MS  = 5000;

// ─── helpers ───

void reset_state_timing() {
  g_state_entered = millis();
  g_frame_counter = 0;
}

void draw_top_message() {
  if (!g_msg[0]) return;
  // Scroll if string is wider than the canvas; otherwise center.
  int w = (int)strlen(g_msg) * BUDDY_CHAR_W;
  int y = (BUDDY_MSG_H - BUDDY_CHAR_H) / 2;
  g_buddy_canvas.setTextColor(BUDDY_WHITE);
  if (w <= BUDDY_CANVAS_W) {
    g_buddy_canvas.setCursor((BUDDY_CANVAS_W - w) / 2, y);
    g_buddy_canvas.print(g_msg);
  } else {
    int x = -g_msg_scroll_x;
    g_buddy_canvas.setCursor(x, y);
    g_buddy_canvas.print(g_msg);
    // advance scroll, wrap with gap
    g_msg_scroll_x += 2;
    if (g_msg_scroll_x > w + 24) g_msg_scroll_x = -BUDDY_CANVAS_W;
  }
}

void draw_bottom_status() {
  // Battery level mark on bottom-right corner. Cheap (no graphical bar);
  // a number is more useful at this tiny size.
  int pct = M5.Power.getBatteryLevel();
  if (pct < 0) pct = 0;
  char buf[8];
  snprintf(buf, sizeof(buf), "%d%%", pct);
  int x = BUDDY_CANVAS_W - (int)strlen(buf) * BUDDY_CHAR_W - 2;
  int y = BUDDY_CANVAS_H - BUDDY_STATUS_H + 2;
  uint16_t col = pct > 20 ? BUDDY_DIM : BUDDY_RED;
  g_buddy_canvas.setTextColor(col);
  g_buddy_canvas.setCursor(x, y);
  g_buddy_canvas.print(buf);
}

void render_current_state(uint32_t t) {
  switch (g_state) {
    case SLEEP:      avatar::doSleep(t);      break;
    case IDLE:       avatar::doIdle(t);       break;
    case BUSY:       avatar::doBusy(t);       break;
    case ATTENTION:  avatar::doAttention(t);  break;
    case CELEBRATE:  avatar::doCelebrate(t);  break;
    case DIZZY:      avatar::doDizzy(t);      break;
    case HEART:      avatar::doHeart(t);      break;
    default:         avatar::doIdle(t);       break;
  }
}

void check_state_ttl(uint32_t now) {
  if (g_state_ttl == 0) return;
  if (now - g_state_entered >= g_state_ttl) {
    set_state(IDLE, 0);
  }
}

void check_message_ttl(uint32_t now) {
  if (!g_msg[0]) return;
  if (g_msg_ttl == 0) return;
  if (now - g_msg_entered >= g_msg_ttl) {
    g_msg[0] = '\0';
  }
}

void check_imu(uint32_t now) {
  float ax = 0, ay = 0, az = 0;
  if (!M5.Imu.getAccelData(&ax, &ay, &az)) return;
  float mag = sqrtf(ax * ax + ay * ay + az * az);

  // shake -> DIZZY
  if (mag > SHAKE_G_THRESH) {
    if (g_shake_started_ms == 0) g_shake_started_ms = now;
    if (now - g_shake_started_ms >= SHAKE_HOLD_MS && g_state != DIZZY) {
      set_state(DIZZY, 3000);
      g_shake_started_ms = 0;
    }
  } else {
    g_shake_started_ms = 0;
  }

  // face-down -> SLEEP. z is gravity along the device's z axis; sign
  // depends on mount orientation. M5Unified normalizes to "z = +1 when
  // device is face-up on a table". So z < -0.8 means face-down.
  if (az < FACEDOWN_Z_THRESH) {
    if (g_facedown_started_ms == 0) g_facedown_started_ms = now;
    if (now - g_facedown_started_ms >= FACEDOWN_HOLD_MS && g_state != SLEEP) {
      set_state(SLEEP, 0);
      g_facedown_started_ms = 0;
    }
  } else {
    g_facedown_started_ms = 0;
  }
}

void check_buttons() {
  // Any button press wakes from SLEEP.
  if (g_state != SLEEP) return;
  if (M5.BtnA.wasPressed() || M5.BtnB.wasPressed() || M5.BtnPWR.wasPressed()) {
    set_state(IDLE, 0);
  }
}

}  // namespace

// ========== public API ==========

void begin() {
  g_buddy_canvas.setColorDepth(16);
  g_buddy_canvas.setPsram(true);
  g_buddy_canvas.createSprite(BUDDY_CANVAS_W, BUDDY_CANVAS_H);
  g_buddy_canvas.setTextWrap(false);
  g_buddy_canvas.setTextSize(1);
  g_buddy_canvas.fillSprite(BUDDY_BG);
  g_buddy_canvas.pushSprite(0, 0);

  g_state = IDLE;
  reset_state_timing();
}

void tick() {
  uint32_t now = millis();
  if (now - g_last_render_ms < FRAME_INTERVAL_MS) return;
  g_last_render_ms = now;

  check_imu(now);
  check_buttons();
  check_state_ttl(now);
  check_message_ttl(now);

  g_buddy_canvas.fillSprite(BUDDY_BG);
  render_current_state(g_frame_counter);
  draw_top_message();
  draw_bottom_status();
  g_buddy_canvas.pushSprite(0, 0);

  g_frame_counter++;
}

State current_state() { return g_state; }

void set_state(State s, uint32_t ttl_ms) {
  if (s == g_state && ttl_ms == 0) return;  // no-op
  g_state = s;
  g_state_ttl = ttl_ms;
  reset_state_timing();
}

void show_message(const char* text, uint32_t ttl_ms) {
  if (!text) {
    g_msg[0] = '\0';
    return;
  }
  size_t n = strlen(text);
  if (n >= sizeof(g_msg)) n = sizeof(g_msg) - 1;
  memcpy(g_msg, text, n);
  g_msg[n] = '\0';
  g_msg_entered  = millis();
  g_msg_ttl      = ttl_ms;
  g_msg_scroll_x = 0;
}

}  // namespace buddy
