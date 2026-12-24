// Pages, buttons, menus, notifications, dim/wake. Contract §8.1-8.3, §8.6.
#include "app.h"
#include "audio.h"
#include "buddy.h"
#include "buddy_common.h"
#include "config.h"
#include "net.h"

#include <M5Unified.h>
#include <time.h>
#include <string>
#include <vector>

extern M5Canvas g_buddy_canvas;

namespace ui {

namespace {
M5Canvas& C = g_buddy_canvas;
const int W = 135, H = 240, TOP_H = 16, BOT_Y = 226;

enum Page { P_PET, P_INBOX, P_STATUS, P_DETAIL };
enum Menu { M_NONE, M_INTERACT, M_REPLY, M_SYSTEM };
Page g_page = P_PET;
Menu g_menu = M_NONE;
int g_menu_cur = 0;
uint32_t g_menu_ms = 0;

const char* const INTERACT_ITEMS[] = {"喂饭", "零食", "玩球"};
const char* const REPLY_ITEMS[] = {"收到啦", "好哒", "想你啦", "晚安", "抱抱"};
const char* const SYSTEM_ITEMS[] = {"WiFi 配网", "重启设备"};

int g_list_cur = 0;
char g_detail_id[24] = "";
uint32_t g_detail_ms = 0;
std::vector<std::string> g_lines;

uint32_t g_last_input = 0;
bool g_dim = false;
char g_toast[64] = "";
uint32_t g_toast_until = 0;

int g_remind_n = UI_REMIND_MAX;
uint32_t g_next_remind = 0, g_flash_until = 0;

core::BtnFsm g_a, g_b;
bool g_swallow_a = false, g_swallow_b = false;
uint32_t g_last_frame = 0;

// ---------- helpers ----------
bool quiet_hours() {
  if (!pet::time_synced()) return false;
  time_t t = time(nullptr);
  struct tm lt;
  localtime_r(&t, &lt);
  return lt.tm_hour >= QUIET_START_HOUR || lt.tm_hour < QUIET_END_HOUR;
}

void chime() { if (!quiet_hours()) audio::beep(1760, 110); }

// Bytes of the UTF-8 sequence at s, never stepping over the terminator
// (a truncated/garbled lead byte must not read past the string).
size_t u8len(const char* s) {
  uint8_t c = (uint8_t)s[0];
  size_t l = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 1;
  for (size_t i = 1; i < l; i++) if (!s[i]) return i;
  return l;
}

void wrap(const char* s, int maxw, std::vector<std::string>& out) {
  out.clear();
  std::string line;
  int w = 0;
  for (size_t i = 0; s[i];) {
    size_t l = u8len(s + i);
    if (s[i] == '\n') { out.push_back(line); line.clear(); w = 0; i++; continue; }
    std::string ch(s + i, l);
    i += l;
    int cw = C.textWidth(ch.c_str());
    if (w + cw > maxw && !line.empty()) { out.push_back(line); line.clear(); w = 0; }
    line += ch;
    w += cw;
  }
  if (!line.empty() || out.empty()) out.push_back(line);
}

std::string fit(const char* s, int maxw) {
  if (C.textWidth(s) <= maxw) return s;
  std::string out;
  int lim = maxw - C.textWidth("..");
  for (size_t i = 0; s[i];) {
    size_t l = u8len(s + i);
    std::string next = out + std::string(s + i, l);
    if (C.textWidth(next.c_str()) > lim) break;
    out = next;
    i += l;
  }
  return out + "..";
}

void fmt_time(uint32_t ts, char* buf, size_t n) {
  if (!ts) { snprintf(buf, n, "--:--"); return; }
  time_t t = ts, now = time(nullptr);
  struct tm a, b;
  localtime_r(&t, &a);
  localtime_r(&now, &b);
  if (a.tm_yday == b.tm_yday && a.tm_year == b.tm_year) strftime(buf, n, "%H:%M", &a);
  else strftime(buf, n, "%m-%d %H:%M", &a);
}

void text(const char* s, int x, int y, uint16_t col, textdatum_t d = top_left) {
  C.setTextDatum(d);
  C.setTextColor(col);
  C.drawString(s, x, y);
}

store::Msg* detail_msg() { return g_detail_id[0] ? store::find(g_detail_id) : nullptr; }

void go(Page p) {
  if (g_page == P_DETAIL && p != P_DETAIL) inbox::stop_play();
  g_page = p;
  g_menu = M_NONE;
  net::status_now();
}

void open_detail(store::Msg* m) {
  if (!m) { go(P_INBOX); return; }
  if (strcmp(g_detail_id, m->id)) inbox::stop_play();
  strncpy(g_detail_id, m->id, sizeof g_detail_id - 1);
  g_detail_ms = millis();
  if (m->type == store::T_TEXT) wrap(m->text, W - 8, g_lines);
  inbox::open(m);
  go(P_DETAIL);
}

void open_menu(Menu m) { g_menu = m; g_menu_cur = 0; g_menu_ms = millis(); }
int menu_len() { return g_menu == M_INTERACT ? 3 : g_menu == M_REPLY ? 5 : g_menu == M_SYSTEM ? 2 : 0; }

// ---------- input ----------
void on_a(core::BtnEv e) {
  if (e == core::B_HOLD) {
    if (g_menu == M_NONE && inbox::rec_start()) buddy::set_override(core::A_HEADPHONE);
    return;
  }
  if (e == core::B_HOLD_END) { if (inbox::recording()) inbox::rec_finish(); return; }
  if (e != core::B_CLICK) return;
  if (g_menu != M_NONE) {
    Menu m = g_menu;
    g_menu = M_NONE;
    if (m == M_INTERACT) {
      if (g_menu_cur == 0) pet::feed(false);
      else if (g_menu_cur == 1) pet::feed(true);
      else pet::play_ball();
    } else if (m == M_REPLY) {
      inbox::send_reply(REPLY_ITEMS[g_menu_cur]);
    } else if (m == M_SYSTEM) {
      if (g_menu_cur == 0) {
        net::portal_start();
      } else {
        toast("重启中...", 1000);
        delay(300);
        ESP.restart();
      }
    }
    return;
  }
  switch (g_page) {
    case P_PET:
      if (store::Msg* m = inbox::oldest_unread()) open_detail(m);
      else pet::pat();
      break;
    case P_DETAIL: {
      store::Msg* m = detail_msg();
      if (m && m->type == store::T_VOICE && (m->flags & store::F_FILE)) inbox::toggle_play(m);
      else if (store::Msg* n = inbox::oldest_unread()) open_detail(n);
      else go(P_INBOX);
      break;
    }
    case P_INBOX: {
      store::Msg* items[store::MAX_MSGS];
      int n = inbox::list(items, store::MAX_MSGS);
      if (n) open_detail(items[g_list_cur < n ? g_list_cur : 0]);
      break;
    }
    case P_STATUS: break;
  }
}

void on_b(core::BtnEv e) {
  if (inbox::recording()) return;
  if (g_menu != M_NONE) {
    if (e == core::B_CLICK) { g_menu_cur = (g_menu_cur + 1) % menu_len(); g_menu_ms = millis(); }
    else if (e == core::B_DOUBLE) g_menu = M_NONE;
    return;
  }
  if (e == core::B_CLICK) {
    switch (g_page) {
      case P_PET: g_list_cur = 0; go(P_INBOX); break;
      case P_INBOX: {
        store::Msg* items[store::MAX_MSGS];
        int n = inbox::list(items, store::MAX_MSGS);
        if (g_list_cur + 1 >= n) go(P_STATUS); else g_list_cur++;
        break;
      }
      case P_STATUS: go(P_PET); break;
      case P_DETAIL: {
        store::Msg* o = inbox::older_than(detail_msg());
        if (o) open_detail(o); else toast("没有更早的了", 1500);
        break;
      }
    }
  } else if (e == core::B_DOUBLE) {
    if (g_page == P_PET) pet::miss_you(); else go(P_PET);
  } else if (e == core::B_HOLD) {
    if (g_page == P_PET) open_menu(M_INTERACT);
    else if (g_page == P_DETAIL) open_menu(M_REPLY);
    else if (g_page == P_STATUS) open_menu(M_SYSTEM);
  }
}

#ifdef NET_SERIAL_BRIDGE
// Bench build only: injected presses (cmd "_btn") go through the same FSMs.
// A press starts when the loop first sees it, so main-loop stalls can't eat it.
struct Fake { uint32_t start, dur, gap; bool started; };
Fake g_fake[2][4];
int g_nfake[2] = {0, 0};
bool fake(int b, uint32_t now) {
  while (g_nfake[b]) {
    Fake& f = g_fake[b][0];
    if (!f.started) { f.started = true; f.start = now; }
    uint32_t e = now - f.start;
    if (e < f.dur) return true;
    if (e < f.dur + f.gap) return false;
    for (int i = 1; i < g_nfake[b]; i++) g_fake[b][i - 1] = g_fake[b][i];
    g_nfake[b]--;
  }
  return false;
}
#endif

bool g_prev_a = false, g_prev_b = false;
void tick_input(uint32_t now) {
  bool pa = M5.BtnA.isPressed(), pb = M5.BtnB.isPressed();
#ifdef NET_SERIAL_BRIDGE
  pa |= fake(0, now);
  pb |= fake(1, now);
#endif
  bool any = (pa && !g_prev_a) || (pb && !g_prev_b) || M5.BtnPWR.wasPressed();
  g_prev_a = pa;
  g_prev_b = pb;
  if (any) {
    bool was_dim = g_dim;
    if (pet::asleep()) { pet::wake_up(); was_dim = true; }
    wake();
    if (was_dim) {          // first press only wakes the screen
      if (pa) g_swallow_a = true;
      if (pb) g_swallow_b = true;
    }
  }
  if (g_swallow_a) { if (!pa) g_swallow_a = false; g_a.reset(); }
  else if (!net::portal_active()) on_a(g_a.update(pa, now, false, UI_HOLD_MS, UI_DOUBLE_MS));
  if (g_swallow_b) { if (!pb) g_swallow_b = false; g_b.reset(); }
  else {
    core::BtnEv eb = g_b.update(pb, now, true, UI_HOLD_MS, UI_DOUBLE_MS);
    if (net::portal_active()) {
      if (eb == core::B_CLICK || eb == core::B_DOUBLE) {
        net::portal_stop();
        go(P_PET);
      }
    } else {
      on_b(eb);
    }
  }
  if (!inbox::recording()) buddy::set_override(-1);
}

void tick_timers(uint32_t now) {
  if (net::portal_active()) {
    g_last_input = now;
    if (g_dim) wake();
    return;
  }
  if (g_menu != M_NONE && now - g_menu_ms >= UI_MENU_TIMEOUT_MS) g_menu = M_NONE;
  bool busy = inbox::recording() || (g_page == P_DETAIL && inbox::is_playing(detail_msg()));
  if (busy) g_last_input = now;
  if (g_page != P_PET && now - g_last_input >= UI_PAGE_TIMEOUT_MS) go(P_PET);

  int unread = inbox::unread();
  if (unread && g_remind_n < UI_REMIND_MAX && (int32_t)(now - g_next_remind) >= 0) {
    g_remind_n++;
    g_next_remind = now + UI_REMIND_EVERY_MS;
    g_flash_until = now + 3000;
    chime();
  }
  if (!unread) g_remind_n = UI_REMIND_MAX;

  const core::Presence& p = pet::presence();
  bool pres_sleep = p.sync && !strcmp(p.act, "sleep");
  // with unread: stay bright for 5 min (bubble/badge stay drawn when dimmed)
  bool want_dim = pet::asleep() ||
                  (now - g_last_input >= (unread ? UI_DIM_UNREAD_MS : UI_DIM_AFTER_MS)) ||
                  (pres_sleep && now - g_last_input >= 10000);
  if (want_dim && !g_dim) { g_dim = true; M5.Display.setBrightness(UI_DIM); }
}

// ---------- drawing ----------
void draw_envelope(int x, int y, uint16_t c) {
  C.drawRect(x, y, 13, 9, c);
  C.drawLine(x, y, x + 6, y + 5, c);
  C.drawLine(x + 12, y, x + 6, y + 5, c);
}

const uint16_t CREAM_BG = 0xF77C;      // #F6EEE6 warm cream (matches source.jpg & PWA)
const uint16_t CREAM_BAR = 0xEF1B;     // #EFE5DA soft warm bottom bar
const uint16_t CREAM_LINE = 0xDE57;    // #DCCBB8 divider
const uint16_t CREAM_INK = 0x3165;     // #312C29 deep espresso text
const uint16_t CREAM_MUTED = 0x734C;   // #756960 muted warm text
const uint16_t CREAM_ACCENT = 0xAAEA;  // #AC5D52 terracotta label
const uint16_t CREAM_GREEN = 0x3C49;   // #3D8A4E crisp green on cream
const uint16_t CREAM_OFF = 0xCDD5;     // #C8B9A8 inactive signal bar
const uint16_t NIGHT_BG = 0x10C4;      // #141A24 cozy dark navy when sleeping
const uint16_t XMAS_BG  = 0x0983;      // #0B301E festive deep pine-green night

bool pet_xmas_theme() {
  if (net::portal_active()) return false;
  if (!(inbox::recording() || g_page == P_PET)) return false;
  if (pet::asleep() || buddy::current() == core::A_SLEEP) return false;
  return pet::xmas_skin() || buddy::current() == core::A_XMAS;
}

bool pet_light_theme() {
  if (net::portal_active()) return false;
  if (!(inbox::recording() || g_page == P_PET)) return false;
  return !pet::asleep() && buddy::current() != core::A_SLEEP && !pet_xmas_theme();
}

void draw_bottom() {
  bool lt = pet_light_theme();
  C.fillRect(0, BOT_Y, W, H - BOT_Y, lt ? CREAM_BAR : BUDDY_BG);
  C.drawFastHLine(0, BOT_Y, W, lt ? CREAM_LINE : 0x2945);
  int unread = inbox::unread();
  if (unread) {
    draw_envelope(3, BOT_Y + 3, BUDDY_HEART);
    char b[8];
    snprintf(b, sizeof b, "%d", unread);
    text(b, 19, BOT_Y + 1, BUDDY_HEART);
  }
  // signal: 3 bars, red X when MQTT is down
  int rssi = net::rssi();
  int bars = !net::connected() ? 0 : rssi > -60 ? 3 : rssi > -72 ? 2 : 1;
  for (int i = 0; i < 3; i++) {
    int h = 3 + i * 3;
    uint16_t c = i < bars ? (lt ? CREAM_GREEN : BUDDY_GREEN) : (lt ? CREAM_OFF : 0x4208);
    C.fillRect(58 + i * 4, BOT_Y + 12 - h, 3, h, c);
  }
  if (!net::connected()) text("x", 71, BOT_Y + 1, BUDDY_RED);
  int pct = M5.Power.getBatteryLevel();
  if (pct < 0) pct = 0;
  char b[8];
  snprintf(b, sizeof b, "%d%%", pct);
  bool chg = M5.Power.isCharging() == m5::Power_Class::is_charging;
  uint16_t bc = chg ? (lt ? CREAM_GREEN : BUDDY_GREEN) : pct > 20 ? (lt ? CREAM_MUTED : BUDDY_DIM) : BUDDY_RED;
  text(b, W - 2, BOT_Y + 1, bc, top_right);
}

void draw_top(const char* title) {
  uint32_t now = millis();
  bool lt = pet_light_theme();
  if (inbox::recording()) {
    uint32_t s = inbox::rec_ms() / 1000;
    if ((now / 400) % 2) C.fillCircle(7, 8, 4, BUDDY_RED);
    char b[32];
    snprintf(b, sizeof b, "录音中 %us", (unsigned)s);
    text(b, 14, 2, BUDDY_RED);
    text("松开发送", W - 2, 2, lt ? CREAM_INK : BUDDY_WHITE, top_right);
    return;
  }
  if ((int32_t)(g_toast_until - now) > 0) {
    text(fit(g_toast, W - 4).c_str(), W / 2, 2, lt ? CREAM_ACCENT : BUDDY_YEL, top_center);
    return;
  }
  if (title) { text(fit(title, W - 4).c_str(), W / 2, 2, BUDDY_WHITE, top_center); return; }
  // PET page: presence label left, clock right
  char clk[8] = "";
  if (pet::time_synced()) {
    time_t t = time(nullptr);
    struct tm lt_tm;
    localtime_r(&t, &lt_tm);
    strftime(clk, sizeof clk, "%H:%M", &lt_tm);
  }
  int cw = clk[0] ? C.textWidth(clk) + 4 : 0;
  if (clk[0]) text(clk, W - 2, 2, lt ? CREAM_MUTED : BUDDY_DIM, top_right);
  const core::Presence& p = pet::presence();
  if (p.sync) text(fit(p.label, W - 6 - cw).c_str(), 3, 2, lt ? CREAM_ACCENT : BUDDY_YEL);
  if (inbox::sending()) text("发送中..", 3, 2, BUDDY_BLUE);
}

void draw_bubble(int head_top, int unread, uint32_t now) {
  if (!unread) return;
  bool flash = (int32_t)(g_flash_until - now) > 0;
  if (flash && (now / 250) % 2) return;
  int x = 92, y = head_top - 6, w = 36, h = 20;
  if (y < TOP_H + 2) y = TOP_H + 2;
  bool lt = pet_light_theme();
  uint16_t bg = flash ? BUDDY_HEART : BUDDY_WHITE;
  uint16_t fg = flash && lt ? BUDDY_WHITE : (lt ? CREAM_INK : BUDDY_BG);
  C.fillRoundRect(x, y, w, h, 6, bg);
  if (lt && !flash) C.drawRoundRect(x, y, w, h, 6, CREAM_INK);
  C.fillTriangle(x + 6, y + h - 1, x + 14, y + h - 1, x + 2, y + h + 6, bg);
  draw_envelope(x + 4, y + 6, fg);
  char b[8];
  snprintf(b, sizeof b, "%d", unread);
  text(b, x + w - 4, y + 4, fg, top_right);
}

void draw_pet(uint32_t now) {
  int top = buddy::draw(now);
  draw_bubble(top, inbox::unread(), now);
  draw_top(nullptr);
}

void draw_inbox() {
  store::Msg* items[store::MAX_MSGS];
  int n = inbox::list(items, store::MAX_MSGS);
  char title[32];
  snprintf(title, sizeof title, "消息 (%d)", n);
  draw_top(title);
  C.drawFastHLine(0, TOP_H, W, 0x2945);
  if (!n) { text("还没有消息", W / 2, 100, BUDDY_DIM, top_center); return; }
  if (g_list_cur >= n) g_list_cur = n - 1;
  const int RH = 26, ROWS = (BOT_Y - TOP_H - 2) / RH;
  int first = g_list_cur >= ROWS ? g_list_cur - ROWS + 1 : 0;
  for (int r = 0; r < ROWS && first + r < n; r++) {
    store::Msg& m = *items[first + r];
    int y = TOP_H + 2 + r * RH;
    bool sel = first + r == g_list_cur;
    if (sel) C.fillRoundRect(1, y, W - 2, RH - 1, 3, 0x3186);
    bool out = m.flags & store::F_OUT;
    bool unread = !out && !(m.flags & store::F_READ);
    if (unread) C.fillCircle(5, y + 7, 3, BUDDY_HEART);
    char pv[640];
    if (m.type == store::T_VOICE)
      snprintf(pv, sizeof pv, "%s[语音] %u\"", out ? "我: " : "", (unsigned)((m.dur_ms + 500) / 1000));
    else
      snprintf(pv, sizeof pv, "%s%s", out ? "我: " : "", m.text);
    for (char* c = pv; *c; c++) if (*c == '\n') *c = ' ';
    text(fit(pv, W - 14).c_str(), 11, y + 1, out ? BUDDY_CYAN : BUDDY_WHITE);
    char tm[24], meta[48];
    fmt_time(m.ts, tm, sizeof tm);
    const char* st = out ? ((m.flags & store::F_READ) ? (m.type == store::T_VOICE ? " 已听" : " 已读") : " 已发送")
                         : (m.flags & store::F_PARTIAL) ? " 不完整" : "";
    snprintf(meta, sizeof meta, "%s%s", tm, st);
    text(meta, 11, y + 13, BUDDY_DIM);
  }
}

void draw_detail(uint32_t now) {
  store::Msg* m = detail_msg();
  if (!m) { go(P_INBOX); return; }
  bool out = m->flags & store::F_OUT;
  char tm[24], title[48];
  fmt_time(m->ts, tm, sizeof tm);
  snprintf(title, sizeof title, "%s%s · %s", out ? "我发的" : "", m->type == store::T_VOICE ? "语音" : "文字", tm);
  draw_top(title);
  C.drawFastHLine(0, TOP_H, W, 0x2945);
  if (m->type == store::T_TEXT) {
    const int LH = 15, Y0 = TOP_H + 4, VIS = (BOT_Y - Y0) / LH;
    int extra = (int)g_lines.size() - VIS;
    int off = 0;   // auto-scroll long text: hold 2.5 s, 1 line/s, hold 2 s, restart
    if (extra > 0) {
      uint32_t cyc = 2500 + extra * 1000 + 2000;
      uint32_t t = (now - g_detail_ms) % cyc;
      off = t < 2500 ? 0 : (int)((t - 2500) / 1000);
      if (off > extra) off = extra;
    }
    C.setClipRect(0, TOP_H + 1, W, BOT_Y - TOP_H - 1);
    for (int i = 0; i < VIS + 1 && off + i < (int)g_lines.size(); i++)
      text(g_lines[off + i].c_str(), 4, Y0 + i * LH, out ? BUDDY_CYAN : BUDDY_WHITE);
    C.clearClipRect();
    return;
  }
  // voice
  bool playing = inbox::is_playing(m);
  int cx = W / 2, cy = 90;
  C.fillCircle(cx, cy, 30, playing ? BUDDY_HEART : 0x3186);
  if (playing) { C.fillRect(cx - 10, cy - 11, 7, 22, BUDDY_WHITE); C.fillRect(cx + 3, cy - 11, 7, 22, BUDDY_WHITE); }
  else C.fillTriangle(cx - 9, cy - 13, cx - 9, cy + 13, cx + 14, cy, BUDDY_WHITE);
  char b[32];
  snprintf(b, sizeof b, "%u.%u 秒", (unsigned)(m->dur_ms / 1000), (unsigned)(m->dur_ms % 1000 / 100));
  text(b, cx, 130, BUDDY_WHITE, top_center);
  C.drawRect(10, 150, W - 20, 6, BUDDY_DIM);
  float p = playing ? inbox::play_progress() : ((m->flags & store::F_READ) && !out ? 1.f : 0.f);
  C.fillRect(11, 151, (int)((W - 22) * p), 4, BUDDY_HEART);
  if (m->flags & store::F_PARTIAL) text("(部分丢失)", cx, 162, BUDDY_DIM, top_center);
  if (out) {
    text((m->flags & store::F_READ) ? "对方已听" : "已发送", cx, 180, BUDDY_DIM, top_center);
  } else {
    text("A 播放/停止", cx, 182, BUDDY_DIM, top_center);
    text("长按B 快捷回复", cx, 198, BUDDY_DIM, top_center);
  }
}

void bar(int y, const char* label, float v, uint16_t col) {
  text(label, 4, y, BUDDY_WHITE);
  C.drawRect(32, y + 2, 72, 9, BUDDY_DIM);
  C.fillRect(33, y + 3, (int)(70 * v / 100), 7, col);
  char b[8];
  snprintf(b, sizeof b, "%d", (int)(v + 0.5f));
  text(b, W - 3, y, BUDDY_DIM, top_right);
}

void draw_status() {
  draw_top("状态");
  C.drawFastHLine(0, TOP_H, W, 0x2945);
  const core::Stats& s = pet::stats();
  bar(20, "饱食", s.food, BUDDY_YEL);
  bar(36, "心情", s.mood, BUDDY_HEART);
  bar(52, "精力", s.energy, BUDDY_GREEN);
  bar(68, "亲密", s.love, BUDDY_PURPLE);
  int y = 90;
  char b[96];
  const core::Presence& p = pet::presence();
  text("我的状态:", 4, y, BUDDY_DIM);
  y += 15;
  if (p.sync) {
    text(fit(p.label, W - 8).c_str(), 4, y, BUDDY_YEL);
    y += 15;
    if (p.until && pet::time_synced()) {
      uint32_t now = pet::now_ts();
      uint32_t left = p.until > now ? (p.until - now + 59) / 60 : 0;
      if (left >= 60) snprintf(b, sizeof b, "还剩 %u 小时 %u 分", (unsigned)(left / 60), (unsigned)(left % 60));
      else snprintf(b, sizeof b, "还剩 %u 分钟", (unsigned)left);
      text(b, 4, y, BUDDY_DIM);
      y += 15;
    }
  } else {
    text("自由模式", 4, y, BUDDY_WHITE);
    y += 15;
  }
  y += 4;
  int pct = M5.Power.getBatteryLevel();
  bool chg = M5.Power.isCharging() == m5::Power_Class::is_charging;
  snprintf(b, sizeof b, "电量 %d%%%s", pct, chg ? " 充电中" : "");
  text(b, 4, y, BUDDY_WHITE); y += 15;
  if (net::rssi()) snprintf(b, sizeof b, "WiFi %ddBm %s", net::rssi(), net::connected() ? "在线" : "离线");
  else if (net::wifi_configured()) snprintf(b, sizeof b, "WiFi 连接中");
  else snprintf(b, sizeof b, "WiFi 未配置");
  text(b, 4, y, net::connected() ? BUDDY_WHITE : BUDDY_RED); y += 15;
  if (pet::time_synced()) {
    time_t t = time(nullptr);
    struct tm lt;
    localtime_r(&t, &lt);
    strftime(b, sizeof b, "%Y-%m-%d %H:%M", &lt);
  } else {
    snprintf(b, sizeof b, "时间未校准");
  }
  text(b, 4, y, BUDDY_WHITE);
  text("长按B 配网/系统", W / 2, BOT_Y - 16, BUDDY_DIM, top_center);
}

void draw_portal() {
  draw_top("WiFi 配网");
  C.drawFastHLine(0, TOP_H, W, 0x2945);
  int y = 26;
  text("1. 手机连接热点:", 6, y, BUDDY_DIM); y += 18;
  C.fillRoundRect(6, y, W - 12, 22, 4, 0x2945);
  text(fit(net::portal_ssid(), W - 20).c_str(), W / 2, y + 4, BUDDY_YEL, top_center); y += 30;
  text("2. 浏览器会自动弹出", 6, y, BUDDY_DIM); y += 16;
  text("或访问:", 6, y, BUDDY_DIM); y += 16;
  text(net::portal_ip(), W / 2, y, BUDDY_CYAN, top_center); y += 26;
  char b[32];
  snprintf(b, sizeof b, "已连手机: %d", net::portal_clients());
  text(b, W / 2, y, BUDDY_GREEN, top_center); y += 22;
  text("保存后自动连网", W / 2, y, BUDDY_DIM, top_center);
  text("按 B 键退出", W / 2, BOT_Y - 18, BUDDY_WHITE, top_center);
}

void draw_menu() {
  if (g_menu == M_NONE) return;
  const char* const* items = g_menu == M_INTERACT ? INTERACT_ITEMS : g_menu == M_REPLY ? REPLY_ITEMS : SYSTEM_ITEMS;
  const char* title = g_menu == M_INTERACT ? "互动" : g_menu == M_REPLY ? "快捷回复" : "系统";
  int n = menu_len();
  const int IH = 18, w = 104, h = 20 + n * IH, x = (W - w) / 2, y = (H - h) / 2;
  C.fillRoundRect(x, y, w, h, 6, 0x18E3);
  C.drawRoundRect(x, y, w, h, 6, BUDDY_YEL);
  text(title, W / 2, y + 3, BUDDY_YEL, top_center);
  for (int i = 0; i < n; i++) {
    int iy = y + 18 + i * IH;
    if (i == g_menu_cur) C.fillRoundRect(x + 4, iy, w - 8, IH - 2, 3, BUDDY_HEART);
    text(items[i], W / 2, iy + 2, BUDDY_WHITE, top_center);
  }
}

void render(uint32_t now) {
  uint16_t bg = pet_light_theme() ? CREAM_BG
                : pet_xmas_theme() ? XMAS_BG
                : ((inbox::recording() || g_page == P_PET) && !net::portal_active() ? NIGHT_BG : BUDDY_BG);
  C.fillSprite(bg);
  if (net::portal_active()) {
    draw_portal();
  } else {
    if (inbox::recording() || g_page == P_PET) draw_pet(now);
    else if (g_page == P_INBOX) draw_inbox();
    else if (g_page == P_STATUS) draw_status();
    else draw_detail(now);
    draw_menu();
  }
  draw_bottom();
  C.pushSprite(0, 0);
}
}  // namespace

// ---------- public ----------
void begin() {
  C.setFont(&fonts::efontCN_12);
  C.setTextWrap(false);
  M5.Display.setBrightness(UI_BRIGHT);
  g_last_input = millis();
}

void tick() {
  uint32_t now = millis();
  tick_input(now);
  tick_timers(now);
  if (now - g_last_frame >= (g_dim ? 200u : 33u)) {   // ~5 fps while dimmed
    g_last_frame = now;
    render(now);
  }
}

void notify_new() {
  wake();
  chime();
  buddy::play(core::A_WALK, 2000);
  uint32_t now = millis();
  g_flash_until = now + 3000;
  g_remind_n = 0;
  g_next_remind = now + UI_REMIND_EVERY_MS;
}

void notify_low_battery(int pct) {
  wake();
  chime();
  char b[40];
  snprintf(b, sizeof b, "电量低(%d%%) 快充电~", pct);
  toast(b, 5000);
}

void draw_ota(int pct, const char* msg) {
  C.fillSprite(BUDDY_BG);
  draw_top("固件升级");
  C.drawFastHLine(0, TOP_H, W, 0x2945);
  char b[16];
  snprintf(b, sizeof b, "%d%%", pct);
  text(b, W / 2, 76, BUDDY_YEL, top_center);
  C.drawRect(14, 102, W - 28, 12, BUDDY_DIM);
  int w = (W - 30) * (pct < 0 ? 0 : pct > 100 ? 100 : pct) / 100;
  if (w > 0) C.fillRect(15, 103, w, 10, BUDDY_GREEN);
  if (msg) text(fit(msg, W - 10).c_str(), W / 2, 130, BUDDY_WHITE, top_center);
  text("请勿断电或重启", W / 2, 152, BUDDY_DIM, top_center);
  draw_bottom();
  C.pushSprite(0, 0);
}

void wake() {
  g_last_input = millis();
  if (g_dim) { g_dim = false; M5.Display.setBrightness(UI_BRIGHT); }
}

void toast(const char* t, uint32_t ms) {
  strncpy(g_toast, t, sizeof g_toast - 1);
  g_toast_until = millis() + ms;
}

#ifdef NET_SERIAL_BRIDGE
void test_press(int b, uint32_t ms, int n) {
  uint32_t now = millis();
  if (b == 2) { wake(); return; }
  (void)now;
  if (n < 1) n = 1;
  if (n > 4) n = 4;
  for (int i = 0; i < n; i++) g_fake[b][i] = Fake{0, ms, 120, false};
  g_nfake[b] = n;
}

void screenshot() {
  net::publish("_shot", (const uint8_t*)C.getBuffer(), W * H * 2);
}
#endif

bool dimmed() { return g_dim; }

const char* page_name() {
  static const char* const N[] = {"pet", "inbox", "status", "detail"};
  return N[g_page];
}

}  // namespace ui
