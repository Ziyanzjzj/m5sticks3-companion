// Presence, free-mode life, stats, events + log paging, cmd, motion, status.
// Contract §4 §5 §6 §7 §8.4 §8.5.
#include "app.h"
#include "audio.h"
#include "buddy.h"
#include "config.h"
#include "net.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <M5Unified.h>
#include <esp_random.h>
#include <math.h>
#include <time.h>

namespace pet {

namespace {
core::EventRing g_ring;
core::Stats g_stats;
uint32_t g_saved_ts = 0;
uint32_t g_decay_ms = 0, g_save_ms = 0;
bool g_stats_dirty = false, g_caught_up = false, g_boot_logged = false;

core::Presence g_pres;
bool g_auto_sleep = false;
uint32_t g_next_roll = 20000;

bool g_log_pending = false;
uint32_t g_log_since = 0;

core::MotionFsm g_motion(MOTION_POKE_G, MOTION_DIZZY_G, MOTION_DIZZY_MS, MOTION_POKE_COOLDOWN);
core::LowBattFsm g_lowbatt(LOW_BATT_PCT, LOW_BATT_CLEAR_PCT, LOW_BATT_REMIND_MS);
uint32_t g_face_since = 0, g_last_dizzy = 0;
bool g_asleep = false;
bool g_xmas_skin = true;

uint32_t g_pat_window = 0;
int g_pat_love = 0;

uint32_t rnd(uint32_t n) { return esp_random() % n; }

void apply_base() {
  core::Anim a;
  if (g_asleep) a = core::A_SLEEP;
  else if (g_pres.sync) a = core::act_anim(g_pres.act);
  else a = g_auto_sleep ? core::A_SLEEP : core::A_IDLE;
  buddy::set_base(a);
}

void add_stats(float f, float m, float e, float l) {
  core::stats_add(g_stats, f, m, e, l);
  g_stats_dirty = true;
}

// ---- MQTT handlers ----
void on_presence(const uint8_t* p, size_t n) {
  JsonDocument d;
  if (n == 0 || deserializeJson(d, p, n)) {
    core::presence_set(g_pres, "free", nullptr, nullptr, 0, 0);
  } else {
    core::presence_set(g_pres, d["mode"] | "free", d["act"] | "", d["label"] | "",
                       d["since"] | 0u, d["until"] | 0u);
  }
  if (core::presence_expired(g_pres, now_ts(), time_synced()))
    core::presence_set(g_pres, "free", nullptr, nullptr, now_ts(), 0);
  Serial.printf("[pet] presence %s %s\n", g_pres.sync ? "sync" : "free", g_pres.act);
  buddy::stop_temp();   // drop free-mode fillers: sync mode follows presence only
  apply_base();
  net::status_now();
}

void on_cmd(const uint8_t* p, size_t n) {
  JsonDocument d;
  if (deserializeJson(d, p, n)) return;
  const char* c = d["cmd"] | "";
  uint32_t ttl_s = d["ttl"] | 0u;
  uint32_t ttl = (ttl_s > 3600 ? 3600 : ttl_s) * 1000u;   // clamp: no overflow
  Serial.printf("[pet] cmd %s\n", c);
#ifdef NET_SERIAL_BRIDGE
  if (!strcmp(c, "_test_events")) {   // bench build only: exercise multi-batch log paging
    for (int i = 0, n = d["n"] | 0; i < n && i < 100; i++) event(core::EV_POKE);
    return;
  }
  if (!strcmp(c, "_btn")) {
    const char* b = d["b"] | "A";
    ui::test_press(*b == 'B' ? 1 : *b == 'P' ? 2 : 0, d["ms"] | 80, d["n"] | 1);
    return;
  }
  if (!strcmp(c, "_shot")) { ui::screenshot(); return; }
#endif
  if (!strcmp(c, "volume")) {
    int v = d["value"] | -1;
    if (v < 0 || v > 255) return;
    audio::set_volume((uint8_t)v);
    store::volume_save((uint8_t)v);
    ui::wake();
    net::status_now();
    return;
  }
  if (!strcmp(c, "theme")) {
    const char* v = d["value"] | "default";
    g_xmas_skin = (!strcmp(v, "xmas"));
    store::theme_save(g_xmas_skin ? 1 : 0);
    ui::wake();
    ui::toast(g_xmas_skin ? "圣诞皮肤已开启" : "已恢复日常皮肤", 2500);
    net::status_now();
    return;
  }
  if (!strcmp(c, "ota")) {
    ota::request(d["url"] | "");
    ui::wake();
    return;
  }
  if (!strcmp(c, "push_cfg")) {
    const char* tok = d["token"].is<const char*>() ? d["token"].as<const char*>() : nullptr;
    const char* url = d["url"].is<const char*>() ? d["url"].as<const char*>() : nullptr;
    net::save_push(tok, url);
    if ((d["test"] | false) && push::configured()) {
      push::notify("🐾 小分身微信推送已开启", "以后发语音、回复消息或按「想你」都会第一时间通知你～");
    }
    net::status_now();
    return;
  }
  if (!strcmp(c, "heart")) {
    buddy::play(core::A_PET, ttl ? ttl : 5000);
    buddy::hearts(ttl ? ttl : 5000);
  } else if (!strcmp(c, "miss_back")) {
    buddy::play(core::A_PET, ttl ? ttl : 5000);
    buddy::hearts(ttl ? ttl : 5000);
    ui::toast("他也想你", 5000);
    audio::beep(1800, 120);
  } else if (!strcmp(c, "poke")) {
    buddy::play(core::A_WAG, ttl ? ttl : 3000);
    ui::toast("他拍了拍你", 3000);
    audio::beep(2400, 80);
  } else if (!strcmp(c, "celebrate")) {
    buddy::play(core::A_HAPPY, ttl ? ttl : 5000);
  } else {
    return;
  }
  ui::wake();
  net::status_now();
}

void on_log_req(const uint8_t* p, size_t n) {
  JsonDocument d;
  uint32_t since = 0;
  if (n && !deserializeJson(d, p, n)) since = d["since_seq"] | 0u;
  g_log_since = since;
  g_log_pending = true;
}

void tick_log() {
  if (!g_log_pending || !net::outbox_empty() || !net::connected()) return;
  core::Event ev[20];
  uint32_t upto;
  bool more;
  int n = g_ring.page(g_log_since, ev, 20, upto, more);
  std::string s = "{\"events\":[";
  char buf[200];
  bool first = true;
  for (int i = 0; i < n; i++) {
    if (!core::event_json(ev[i], buf, sizeof buf)) continue;
    if (!first) s += ',';
    s += buf;
    first = false;
  }
  snprintf(buf, sizeof buf, "],\"upto\":%u,\"more\":%s}", (unsigned)upto, more ? "true" : "false");
  s += buf;
  net::post(T_LOG, s);
  g_log_since = upto;
  g_log_pending = more;
}

// ---- stats ----
bool sleeping() {
  return g_asleep || g_auto_sleep || (g_pres.sync && !strcmp(g_pres.act, "sleep"));
}

void tick_stats(uint32_t now) {
  if (!g_caught_up && time_synced()) {
    g_caught_up = true;
    uint32_t dt = core::catchup_seconds(now_ts(), now / 1000, g_saved_ts);
    Serial.printf("[pet] stats catch-up %u s\n", (unsigned)dt);
    if (dt) { core::stats_decay(g_stats, dt, false); g_stats_dirty = true; }
  }
  if (now - g_decay_ms >= 60000) {
    core::stats_decay(g_stats, (now - g_decay_ms) / 1000, sleeping());
    g_decay_ms = now;
    g_stats_dirty = true;
  }
  if (g_stats_dirty && now - g_save_ms >= 60000) {
    g_save_ms = now;
    g_stats_dirty = false;
    // unsynced: keep the previous saved_ts (we can't date this snapshot);
    // a 0 would disable offline catch-up after the next reboot
    if (time_synced()) g_saved_ts = now_ts();
    store::stats_save(g_stats, g_saved_ts);
  }
}

// ---- free mode ----
void tick_life(uint32_t now) {
  if (core::presence_expired(g_pres, now_ts(), time_synced())) {
    core::presence_set(g_pres, "free", nullptr, nullptr, now_ts(), 0);
    net::status_now();
  }
  if (g_pres.sync) { g_auto_sleep = false; apply_base(); return; }
  if (g_stats.energy < 20) g_auto_sleep = true;
  else if (g_stats.energy >= 60) g_auto_sleep = false;
  apply_base();
  if ((int32_t)(now - g_next_roll) < 0) return;
  g_next_roll = now + 20000 + rnd(20000);
  if (g_auto_sleep || g_asleep || buddy::playing_temp()) return;
  uint32_t r = rnd(100);
  if (g_stats.food < 30 && r < 40) buddy::play(core::A_SAD, 3000);
  else if (g_stats.mood > 70 && r < 50) buddy::play(core::A_HAPPY, 3000);
  else if (r < 70) buddy::play(r % 2 ? core::A_WALK : core::A_SIT, 4000 + rnd(3000));
}

// ---- motion (§8.5) ----
void tick_motion(uint32_t now) {
  float ax, ay, az;
  if (!M5.Imu.getAccel(&ax, &ay, &az)) return;
  float g = sqrtf(ax * ax + ay * ay + az * az);

  if (az < FACEDOWN_Z) {
    if (!g_face_since) g_face_since = now ? now : 1;
    if (!g_asleep && now - g_face_since >= FACEDOWN_HOLD_MS) {
      g_asleep = true;
      event(core::EV_SLEEP);
      apply_base();
      net::status_now();
    }
  } else {
    g_face_since = 0;
    if (g_asleep && az > FACEDOWN_Z + 0.3f) wake_up();
  }

  core::MotionEv m = g_motion.update(now, g);
  if (g_asleep || m == core::M_NONE) return;
  ui::wake();
  if (m == core::M_POKE) {
    event(core::EV_POKE);
    buddy::play(core::A_HAPPY, 1800);
    add_stats(0, 2, 0, 0);
    interacted();
  } else {
    event(core::EV_DIZZY);
    bool again = g_last_dizzy && now - g_last_dizzy < 6000;
    g_last_dizzy = now;
    buddy::play(again ? core::A_ANGRY : core::A_SAD, 3000);
    add_stats(0, -10, 0, 0);
  }
  net::status_now();
}
}  // namespace

// ---------- public ----------
bool time_synced() { return time(nullptr) > 1700000000; }
uint32_t now_ts() { return time_synced() ? (uint32_t)time(nullptr) : 0; }
const core::Stats& stats() { return g_stats; }
const core::Presence& presence() { return g_pres; }
bool asleep() { return g_asleep; }
bool xmas_skin() { return g_xmas_skin; }

void wake_up() {
  if (!g_asleep) return;
  g_asleep = false;
  g_face_since = 0;
  event(core::EV_WAKE);
  apply_base();
  net::status_now();
}

void event(uint8_t type, const char* s1, const char* s2, uint32_t num) {
  uint32_t slot = g_ring.add(type, now_ts(), s1, s2, num);
  store::event_put(g_ring, slot);
  char buf[200];
  if (core::event_json(g_ring.at_slot(slot), buf, sizeof buf)) net::post(T_EVENT, buf);
  Serial.printf("[pet] event %s\n", buf);
}

void interacted() { g_stats.idle_s = 0; g_stats_dirty = true; }

void pat() {
  event(core::EV_PAT);
  buddy::play(core::A_HUG, 2500);
  buddy::hearts(2500);
  uint32_t now = millis();
  if (now - g_pat_window >= 3600000UL) { g_pat_window = now; g_pat_love = 0; }
  float love = g_pat_love < 5 ? 2 : 0;
  g_pat_love++;
  add_stats(0, 3, 0, love);
  interacted();
  net::status_now();
}

void feed(bool snack) {
  event(core::EV_FEED, snack ? "snack" : "rice");
  buddy::play(core::A_EAT, 3000);
  if (snack) add_stats(10, 10, 0, 0); else add_stats(30, 0, 0, 0);
  interacted();
  net::status_now();
}

void play_ball() {
  event(core::EV_PLAY, "ball");
  buddy::play(core::A_HAPPY, 3000);
  add_stats(0, 20, -10, 0);
  interacted();
  net::status_now();
}

void miss_you() {
  event(core::EV_MISS_YOU);
  char mb[64];
  snprintf(mb, sizeof mb, "{\"seq\":%u,\"ts\":%u}", (unsigned)g_ring.last_seq, (unsigned)now_ts());
  net::post(T_MB_MISS, mb, true);  // retained miss_you alert (survives immediate power-off!)
  buddy::play(core::A_PET, 3000);
  buddy::hearts(3000);
  ui::toast("已告诉他", 3000);
  add_stats(0, 0, 0, 3);
  interacted();
  static uint32_t last_push = 0;
  uint32_t now = millis();
  if (!last_push || now - last_push >= PUSH_MISS_COOLDOWN_MS) {
    last_push = now ? now : 1;
    push::notify("💗 她在想你了！", "她在设备上按了「想你」，点开小分身回应一下吧～");
  }
  net::status_now();
}

void msg_received() { add_stats(0, 5, 0, 0); }
void msg_consumed() { add_stats(0, 0, 0, 3); interacted(); }
void voice_sent() { add_stats(0, 0, 0, 5); interacted(); }

std::string status_json() {
  JsonDocument d;
  d["fw"] = FW_VERSION;
  d["ts"] = now_ts();
  d["uptime"] = millis() / 1000;
  d["battery"] = (int)M5.Power.getBatteryLevel();
  d["charging"] = M5.Power.isCharging() == m5::Power_Class::is_charging;
  d["rssi"] = net::rssi();
  d["anim"] = core::anim_name(buddy::current());
  d["mode"] = g_pres.sync ? "sync" : "free";
  d["act"] = g_pres.sync ? g_pres.act : "";
  d["unread"] = inbox::unread();
  d["page"] = ui::page_name();
  d["asleep"] = g_asleep;
  JsonObject s = d["stats"].to<JsonObject>();
  s["food"] = (int)lroundf(g_stats.food);
  s["mood"] = (int)lroundf(g_stats.mood);
  s["energy"] = (int)lroundf(g_stats.energy);
  s["love"] = (int)lroundf(g_stats.love);
  d["time_synced"] = time_synced();
  d["last_event_seq"] = g_ring.last_seq;
  d["volume"] = audio::volume();
  d["push"] = push::configured();
  d["theme"] = g_xmas_skin ? "xmas" : "default";
  d["mb"] = true;
  std::string out;
  serializeJson(d, out);
  return out;
}

void begin() {
  store::events_load(g_ring);
  if (!store::stats_load(g_stats, g_saved_ts)) g_saved_ts = 0;
  Serial.printf("[pet] last_seq=%u stats f%.0f m%.0f e%.0f l%.0f saved_ts=%u\n",
                (unsigned)g_ring.last_seq, g_stats.food, g_stats.mood, g_stats.energy,
                g_stats.love, (unsigned)g_saved_ts);
  audio::set_volume(store::volume_load());
  g_xmas_skin = (store::theme_load() != 0);
  apply_base();
  net::on(T_PRESENCE, on_presence);
  net::on(T_CMD, on_cmd);
  net::on(T_LOG_REQ, on_log_req);
  net::status_builder(status_json);
}

void tick() {
  uint32_t now = millis();
  if (!g_boot_logged && (time_synced() || now > 20000)) {
    g_boot_logged = true;
    event(core::EV_BOOT, FW_VERSION);
  }
  tick_motion(now);
  static uint32_t last_1s = 0;
  if (now - last_1s >= 1000) {
    last_1s = now;
    tick_stats(now);
    tick_life(now);
    if (now >= 10000) {
      int pct = M5.Power.getBatteryLevel();
      bool chg = M5.Power.isCharging() == m5::Power_Class::is_charging;
      core::LowBattEv lb = g_lowbatt.update(now, pct, chg);
      if (lb == core::LB_ENTER) {
        event(core::EV_LOW_BATTERY, "", "", (uint32_t)pct);
        ui::notify_low_battery(pct);
        char bmsg[96];
        snprintf(bmsg, sizeof bmsg, "设备电量仅剩 %d%%，记得提醒充电哦～", pct);
        push::notify("🪫 小分身电量偏低", bmsg);
        if (!g_pres.sync && !g_asleep) buddy::play(core::A_SAD, 3000);
        net::status_now();
      } else if (lb == core::LB_REMIND) {
        ui::notify_low_battery(pct);
      }
    }
  }
  tick_log();
}

}  // namespace pet
