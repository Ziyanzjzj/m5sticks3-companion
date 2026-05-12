// ASCII puppy character — 7 animation states for the buddy state machine.
//
// Each state function takes a monotonically-increasing tick counter `t`
// (advances once per rendered frame at ~30 FPS) and draws into the
// shared M5Canvas via buddy_common helpers. The buddy.cpp renderer
// dispatches to these functions every frame.
//
// Art format: 5 lines of 12 ASCII chars per pose; rendered with the
// default M5GFX 6x8 font centered on the canvas.

#include "../buddy_common.h"
#include <stdint.h>

namespace dog {

// "Golden retriever" body color in RGB565. Matches BUDDY_YEL but kept
// local so the species can override its own hue independently.
constexpr uint16_t DOG_BODY = 0xEF49;

// ─── SLEEP ───  curled up, gentle breathing, Z particles drifting up
void doSleep(uint32_t t) {
  static const char* const REST[5]    = { "            ", "   /^---^\\  ", "  ( -.-  )  ", "  (       ) ", "  `~~~~~~~~`" };
  static const char* const BREATHE[5] = { "            ", "   /^---^\\  ", "  ( -.-  )_ ", " `~       `~", "  `~~~~~~~~`" };
  static const char* const CURL[5]    = { "            ", "   /^---^\\  ", "  ( u.u  )  ", "  (       )~", "  `~~~~~~~~`" };
  const char* const* P[3] = { REST, BREATHE, CURL };
  static const uint8_t SEQ[] = { 0,1,0,1,0,1,2,2,0,1,0,1,2,1 };
  uint8_t beat = (t / 5) % sizeof(SEQ);
  buddyPrintSprite(P[SEQ[beat]], 5, 0, DOG_BODY);

  int p1 = t % 12;
  int p2 = (t + 5) % 12;
  buddySetColor(BUDDY_DIM);
  buddySetCursor(BUDDY_X_CENTER + 18 + p1, BUDDY_Y_OVERLAY + 18 - p1 * 2);
  buddyPrint("z");
  buddySetColor(BUDDY_WHITE);
  buddySetCursor(BUDDY_X_CENTER + 24 + p2, BUDDY_Y_OVERLAY + 14 - p2);
  buddyPrint("Z");
}

// ─── IDLE ───  blink, look around, wag tail, ear-twitch
void doIdle(uint32_t t) {
  static const char* const REST[5]   = { "            ", "   /^___^\\  ", "  ( o   o ) ", "  (   w   ) ", " /(\")_(\")\\ " };
  static const char* const LOOK_L[5] = { "            ", "   /^___^\\  ", "  (o     o) ", "  (   w   ) ", " /(\")_(\")\\ " };
  static const char* const LOOK_R[5] = { "            ", "   /^___^\\  ", "  ( o    o) ", "  (   w   ) ", " /(\")_(\")\\ " };
  static const char* const BLINK[5]  = { "            ", "   /^___^\\  ", "  ( -   - ) ", "  (   w   ) ", " /(\")_(\")\\ " };
  static const char* const WAG_L[5]  = { "            ", "   /^___^\\  ", "  ( o   o ) ", "  (   w   )~", " /(\")_(\")  " };
  static const char* const WAG_R[5]  = { "            ", "   /^___^\\  ", "  ( o   o ) ", " ~(   w   ) ", "   (\")_(\")\\" };
  static const char* const EAR_T[5]  = { "            ", "  /^___^\\   ", "  ( o   o ) ", "  (   w   ) ", " /(\")_(\")\\ " };
  const char* const* P[7] = { REST, LOOK_L, LOOK_R, BLINK, WAG_L, WAG_R, EAR_T };
  static const uint8_t SEQ[] = {
    0,0,3,0,1,0,2,0,
    4,5,4,5,4,5,
    0,6,0,3,0,
    0,4,5,4,0
  };
  uint8_t beat = (t / 5) % sizeof(SEQ);
  buddyPrintSprite(P[SEQ[beat]], 5, 0, DOG_BODY);
}

// ─── BUSY ───  mouth moves like the dog is speaking + "..." dots ticker
void doBusy(uint32_t t) {
  static const char* const SPEAK_O[5] = { "    .       ", "   /^___^\\  ", "  ( o   o ) ", "  (   O   ) ", " /(\")_(\")\\ " };
  static const char* const SPEAK_W[5] = { "      .     ", "   /^___^\\  ", "  ( o   o ) ", "  (   w   ) ", " /(\")_(\")\\ " };
  static const char* const SPEAK_U[5] = { "    .   .   ", "   /^___^\\  ", "  ( o   o ) ", "  (   u   ) ", " /(\")_(\")\\ " };
  const char* const* P[3] = { SPEAK_O, SPEAK_W, SPEAK_U };
  static const uint8_t SEQ[] = { 0,1,0,2,1,0,2,0 };
  uint8_t beat = (t / 3) % sizeof(SEQ);
  buddyPrintSprite(P[SEQ[beat]], 5, 0, DOG_BODY);

  static const char* const DOTS[] = { ".  ", ".. ", "...", " ..", "  .", "   " };
  buddySetColor(BUDDY_WHITE);
  buddySetCursor(BUDDY_X_CENTER + 22, BUDDY_Y_OVERLAY + 14);
  buddyPrint(DOTS[t % 6]);
}

// ─── ATTENTION ───  ears up, dilated pupils, occasional "WOOF!" pose + blinking !
void doAttention(uint32_t t) {
  static const char* const ALERT[5] = { "            ", "   /\\___/\\  ", "  ( O   O ) ", "  (   v   ) ", " /(\")_(\")\\ " };
  static const char* const BARK[5]  = { "  WOOF!     ", "   /\\___/\\  ", "  ( O   O ) ", "  (   D   ) ", " /(\")_(\")\\ " };
  const char* const* P[2] = { ALERT, BARK };
  static const uint8_t SEQ[] = { 0,1,0,1,0,0,1,0 };
  uint8_t beat = (t / 4) % sizeof(SEQ);
  buddyPrintSprite(P[SEQ[beat]], 5, 0, DOG_BODY);

  if ((t / 2) & 1) {
    buddySetColor(BUDDY_YEL);
    buddySetCursor(BUDDY_X_CENTER - 4, BUDDY_Y_OVERLAY);
    buddyPrint("!");
  }
}

// ─── CELEBRATE ───  crouch → jump → spin, with confetti raining
void doCelebrate(uint32_t t) {
  static const char* const CROUCH[5] = { "            ", "   /^___^\\  ", "  ( ^   ^ ) ", "  (   W   ) ", " /(\")_(\")\\ " };
  static const char* const JUMP[5]   = { "  \\^___^/   ", "    /\\_/\\   ", "  ( ^   ^ ) ", "  (   W   ) ", "   (\")_(\")  " };
  static const char* const SPIN[5]   = { "            ", "   /^___^\\  ", "  ( >   < ) ", " ~(   W   )~", "   (\")_(\")  " };
  const char* const* P[3] = { CROUCH, JUMP, SPIN };
  static const uint8_t SEQ[]     = { 0,1,0,1, 2,2, 0,1,0,1, 2,2 };
  static const int8_t Y_SHIFT[] = { 0,-4,0,-4, 0,0, 0,-4,0,-4, 0,0 };
  uint8_t beat = (t / 3) % sizeof(SEQ);
  buddyPrintSprite(P[SEQ[beat]], 5, Y_SHIFT[beat], DOG_BODY);

  static const uint16_t cols[] = { BUDDY_YEL, BUDDY_HEART, BUDDY_CYAN, BUDDY_GREEN };
  for (int i = 0; i < 5; i++) {
    int phase = (t * 2 + i * 9) % 22;
    int x = BUDDY_X_CENTER - 30 + i * 13;
    int y = BUDDY_Y_OVERLAY - 6 + phase;
    if (y > BUDDY_Y_BASE + 20 || y < 0) continue;
    buddySetColor(cols[i % 4]);
    buddySetCursor(x, y);
    buddyPrint((i + (int)(t / 2)) & 1 ? "*" : ".");
  }
}

// ─── DIZZY ───  head tilts side-to-side with orbiting stars
void doDizzy(uint32_t t) {
  static const char* const TILT_L[5] = { "            ", "  /^---^\\   ", " ( @   @ )  ", " (   ~   )  ", " (\")__(\")   " };
  static const char* const TILT_R[5] = { "            ", "    /^---^\\ ", "  ( @   @ ) ", "  (   ~   ) ", "    (\")__(\")" };
  static const char* const SPLAT[5]  = { "            ", "   /^---^\\  ", "  ( x   x ) ", "  (   -   ) ", " /(\")__(\")\\~" };
  const char* const* P[3] = { TILT_L, TILT_R, SPLAT };
  static const uint8_t SEQ[]     = { 0,1,0,1, 2,2, 0,1,0,1 };
  static const int8_t X_SHIFT[] = { -3,3,-3,3, 0,0, -3,3,-3,3 };
  uint8_t beat = (t / 4) % sizeof(SEQ);
  buddyPrintSprite(P[SEQ[beat]], 5, 0, DOG_BODY, X_SHIFT[beat]);

  static const int8_t OX[] = { 0, 5, 7, 5, 0, -5, -7, -5 };
  static const int8_t OY[] = { -5, -3, 0, 3, 5, 3, 0, -3 };
  uint8_t p1 = t % 8;
  buddySetColor(BUDDY_CYAN);
  buddySetCursor(BUDDY_X_CENTER + OX[p1] - 2, BUDDY_Y_OVERLAY + 6 + OY[p1]);
  buddyPrint("*");
}

// ─── HEART ───  blushing, <3 eyes, drifting hearts rising
void doHeart(uint32_t t) {
  static const char* const DREAMY[5] = { "            ", "   /^___^\\  ", "  ( ^   ^ ) ", "  (   u   ) ", " /(\")_(\")~ " };
  static const char* const BLUSH[5]  = { "            ", "   /^___^\\  ", "  (#^   ^#) ", "  (   u   ) ", " /(\")_(\")\\ " };
  static const char* const HEART_E[5]= { "            ", "   /^___^\\  ", "  ( <3 <3 ) ", "  (   u   ) ", " /(\")_(\")~ " };
  const char* const* P[3] = { DREAMY, BLUSH, HEART_E };
  static const uint8_t SEQ[] = { 0,0,1,2,2,0,1,0 };
  uint8_t beat = (t / 5) % sizeof(SEQ);
  buddyPrintSprite(P[SEQ[beat]], 5, 0, DOG_BODY);

  buddySetColor(BUDDY_HEART);
  for (int i = 0; i < 5; i++) {
    int phase = (t + i * 4) % 16;
    int y = BUDDY_Y_OVERLAY + 16 - phase;
    if (y < -2 || y > BUDDY_CANVAS_H - BUDDY_STATUS_H) continue;
    int x = BUDDY_X_CENTER - 20 + i * 8;
    buddySetCursor(x, y);
    buddyPrint("v");
  }
}

}  // namespace dog
