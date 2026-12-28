// Pure companion logic. See core.h.
#include "core.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

namespace core {

static const char* const ANIM_NAMES[A_COUNT] = {
  "idle", "walk", "happy", "sad", "sleep", "angry", "eat",
  "wag", "sit", "headphone", "coding", "pet",
  "work", "game", "tired", "movie", "workout", "drink", "hug",
  "drive", "hungry", "xmas" };
const char* anim_name(Anim a) { return a < A_COUNT ? ANIM_NAMES[a] : "idle"; }

// ---------- message id ----------
std::string make_msg_id(char prefix, uint64_t ms, uint32_t rnd) {
  static const char D[] = "0123456789abcdefghijklmnopqrstuvwxyz";
  char t[16]; int n = 0;
  do { t[n++] = D[ms % 36]; ms /= 36; } while (ms && n < 14);
  std::string s(1, prefix);
  s += '_';
  while (n) s += t[--n];
  s += '_';
  for (int i = 0; i < 4; i++) { s += D[rnd % 36]; rnd /= 36; }
  return s;
}

bool valid_id(const char* id) {
  if (!id || !*id) return false;
  size_t n = 0;
  for (const char* p = id; *p; ++p, ++n) {
    char c = *p;
    bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '_' || c == '-';
    if (!ok || n >= 23) return false;
  }
  return true;
}

// ---------- WUF2 ----------
static uint16_t rd16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static void wr16(uint8_t* p, uint16_t v) { p[0] = v & 0xFF; p[1] = v >> 8; }

bool wuf2_parse(const uint8_t* p, size_t len, Wuf2& w) {
  if (!p || len < WUF2_HDR) return false;
  if (p[0] != 'W' || p[1] != 'U' || p[2] != 'F' || p[3] != '2') return false;
  w.sr = rd16(p + 4); w.ch = p[6]; w.bits = p[7];
  w.seq = rd16(p + 8); w.total = rd16(p + 10);
  memcpy(w.id, p + 12, 24); w.id[24] = 0;
  w.pcm = p + WUF2_HDR;
  w.n = (len - WUF2_HDR) / 2;
  if (!valid_sr(w.sr)) return false;
  if (w.ch != 1 || w.bits != 16 || w.total == 0 || w.seq >= w.total) return false;
  if (w.n > WUF2_MAX_SAMPLES || !valid_id(w.id)) return false;
  return true;
}

size_t wuf2_build(uint8_t* o, size_t cap, uint16_t sr, uint16_t seq, uint16_t total,
                  const char* id, const int16_t* pcm, size_t n) {
  size_t len = WUF2_HDR + n * 2;
  if (len > cap) return 0;
  o[0] = 'W'; o[1] = 'U'; o[2] = 'F'; o[3] = '2';
  wr16(o + 4, sr); o[6] = 1; o[7] = 16;
  wr16(o + 8, seq); wr16(o + 10, total);
  memset(o + 12, 0, 24);
  strncpy((char*)o + 12, id, 24);
  for (size_t i = 0; i < n; i++) wr16(o + WUF2_HDR + i * 2, (uint16_t)pcm[i]);
  return len;
}

void* (*big_alloc)(size_t) = malloc;
void BigFree::operator()(void* p) const { free(p); }

bool VoiceAsm::alloc(uint16_t t) {
  if (total || !t || t > VOICE_MAX_CHUNKS) return total > 0;
  buf.reset((int16_t*)big_alloc((size_t)t * WUF2_MAX_SAMPLES * 2));
  if (!buf) { oom = true; return false; }
  total = t;
  len.assign(t, 0xFFFF);
  return true;
}

void VoiceAsm::meta(uint32_t dur, uint16_t sr_, uint16_t chunks_, uint32_t ts_,
                    uint32_t show_at_, uint32_t now) {
  has_meta = true; dur_ms = dur; ts = ts_; show_at = show_at_;
  if (valid_sr(sr_)) sr = sr_;
  alloc(chunks_);
  last_ms = now;
}

void VoiceAsm::chunk(const Wuf2& w, uint32_t now) {
  last_ms = now;
  if (!alloc(w.total)) return;
  if (!has_meta) sr = w.sr;               // wuf2_parse guarantees a valid rate
  if (w.seq >= total || len[w.seq] != 0xFFFF) return;
  int16_t* d = buf.get() + (size_t)w.seq * WUF2_MAX_SAMPLES;
  for (size_t i = 0; i < w.n; i++) d[i] = (int16_t)rd16(w.pcm + i * 2);
  len[w.seq] = (uint16_t)w.n;
  n_got++;
}

size_t VoiceAsm::finish(bool& partial) {
  partial = !(total > 0 && n_got >= total);
  if (!buf) return 0;
  size_t typ = 0;  // typical chunk size: largest seen
  for (uint16_t l : len) if (l != 0xFFFF && l > typ) typ = l;
  if (!typ) typ = WUF2_MAX_SAMPLES;
  // write position never passes the next slot start (typ <= 1024), so an
  // in-place forward compaction is safe
  size_t w = 0;
  for (size_t i = 0; i < total; i++) {
    int16_t* src = buf.get() + i * WUF2_MAX_SAMPLES;
    if (len[i] != 0xFFFF) { memmove(buf.get() + w, src, len[i] * 2); w += len[i]; }
    else { memset(buf.get() + w, 0, typ * 2); w += typ; }
  }
  return w;
}

VoiceAsm& VoiceAssembler::get(const char* id, uint32_t now) {
  for (auto& s : slots) if (s.id == id) return s;
  if (slots.size() >= MAX) {
    size_t old = 0;
    for (size_t i = 1; i < slots.size(); i++) if (slots[i].last_ms < slots[old].last_ms) old = i;
    slots.erase(slots.begin() + old);
  }
  slots.emplace_back();
  slots.back().id = id;
  slots.back().last_ms = now;
  return slots.back();
}

int VoiceAssembler::ready(uint32_t now, uint32_t timeout_ms) const {
  for (size_t i = 0; i < slots.size(); i++)
    if (slots[i].complete() || slots[i].timed_out(now, timeout_ms)) return (int)i;
  return -1;
}

// ---------- events ----------
static const char* const EV_NAMES[EV_COUNT] = {
  "boot", "pat", "feed", "play", "poke", "dizzy", "miss_you",
  "read", "played", "voice_sent", "reply_sent", "sleep", "wake",
  "low_battery" };
const char* ev_name(uint8_t t) { return t < EV_COUNT ? EV_NAMES[t] : "unknown"; }

size_t event_json(const Event& e, char* out, size_t cap) {
  char data[96];
  switch (e.type) {
    case EV_BOOT:        snprintf(data, sizeof data, "{\"fw\":\"%s\"}", e.s1); break;
    case EV_FEED:
    case EV_PLAY:        snprintf(data, sizeof data, "{\"item\":\"%s\"}", e.s1); break;
    case EV_READ:        snprintf(data, sizeof data, "{\"id\":\"%s\"}", e.s1); break;
    case EV_PLAYED:
    case EV_VOICE_SENT:  snprintf(data, sizeof data, "{\"id\":\"%s\",\"dur_ms\":%u}", e.s1, (unsigned)e.num); break;
    case EV_REPLY_SENT:  snprintf(data, sizeof data, "{\"id\":\"%s\",\"text\":\"%s\"}", e.s1, e.s2); break;
    case EV_LOW_BATTERY: snprintf(data, sizeof data, "{\"battery\":%u}", (unsigned)e.num); break;
    default:             strcpy(data, "{}");
  }
  int n = snprintf(out, cap, "{\"seq\":%u,\"ts\":%u,\"type\":\"%s\",\"data\":%s}",
                   (unsigned)e.seq, (unsigned)e.ts, ev_name(e.type), data);
  return (n > 0 && (size_t)n < cap) ? (size_t)n : 0;
}

void EventRing::clear() { memset(slots, 0, sizeof slots); last_seq = 0; }

void EventRing::rebuild() {
  last_seq = 0;
  for (uint32_t i = 0; i < N; i++) {
    // discard garbage: a slot must hold a seq that maps to it
    if (slots[i].seq && slots[i].seq % N != i) memset(&slots[i], 0, sizeof(Event));
    if (slots[i].seq > last_seq) last_seq = slots[i].seq;
  }
}

uint32_t EventRing::add(uint8_t type, uint32_t ts, const char* s1, const char* s2, uint32_t num) {
  uint32_t seq = ++last_seq;
  uint32_t i = seq % N;
  Event& e = slots[i];
  memset(&e, 0, sizeof e);
  e.seq = seq; e.ts = ts; e.type = type; e.num = num;
  strncpy(e.s1, s1 ? s1 : "", sizeof e.s1 - 1);
  strncpy(e.s2, s2 ? s2 : "", sizeof e.s2 - 1);
  return i;
}

int EventRing::page(uint32_t since, Event* out, int max, uint32_t& upto, bool& more) const {
  int n = 0;
  upto = last_seq;
  more = false;
  uint32_t first = last_seq >= N ? last_seq - N + 1 : 1;
  uint32_t s = since + 1 > first ? since + 1 : first;
  for (; s <= last_seq; s++) {
    const Event& e = slots[s % N];
    if (e.seq != s) continue;      // hole (e.g. corrupted slot)
    if (n == max) { more = true; break; }
    out[n++] = e;
    upto = s;
  }
  return n;
}

// ---------- stats ----------
static float clampf(float v) { return v < STAT_MIN ? STAT_MIN : (v > STAT_MAX ? STAT_MAX : v); }
void stats_clamp(Stats& s) {
  s.food = clampf(s.food); s.mood = clampf(s.mood);
  s.energy = clampf(s.energy); s.love = clampf(s.love);
}

void stats_decay(Stats& s, uint32_t dt_s, bool asleep) {
  // Step at most 10 min at a time so "food<20 -> extra mood loss" kicks in
  // at the right moment during long offline catch-ups.
  while (dt_s > 600) { stats_decay(s, 600, asleep); dt_s -= 600; }
  float h = dt_s / 3600.0f;
  bool hungry = s.food < 20;
  s.food -= 8 * h;
  s.mood -= (hungry ? 8 : 4) * h;
  s.energy += (asleep ? 20 : -5) * h;
  uint32_t before = s.idle_s;
  s.idle_s += dt_s;
  const uint32_t DAY = 24 * 3600;
  if (s.idle_s > DAY) {
    uint32_t over = s.idle_s - (before > DAY ? before : DAY);
    s.love -= 2 * over / 3600.0f;
  }
  stats_clamp(s);
}

void stats_add(Stats& s, float food, float mood, float energy, float love) {
  s.food += food; s.mood += mood; s.energy += energy; s.love += love;
  stats_clamp(s);
}

uint32_t catchup_seconds(uint32_t now_ts, uint32_t uptime_s, uint32_t saved_ts) {
  if (!saved_ts || now_ts < uptime_s) return 0;
  uint32_t boot_ts = now_ts - uptime_s;
  if (boot_ts <= saved_ts) return 0;
  uint32_t d = boot_ts - saved_ts;
  return d > 48 * 3600 ? 48 * 3600 : d;
}

// ---------- presence ----------
struct ActInfo { const char* act; const char* label; Anim anim; };
static const ActInfo ACTS[] = {
  {"xmas", "圣诞快乐", A_XMAS},
  {"eat", "我在吃饭", A_EAT},         {"hungry", "我饿啦", A_HUNGRY},
  {"drink", "在喝奶茶", A_DRINK},     {"work", "我在上班", A_WORK},
  {"code", "我在写代码", A_CODING},   {"drive", "在开车", A_DRIVE},
  {"music", "我在听歌", A_HEADPHONE}, {"game", "打游戏中", A_GAME},
  {"movie", "在看剧", A_MOVIE},       {"workout", "在运动", A_WORKOUT},
  {"tired", "好累呀", A_TIRED},       {"sleep", "我睡啦", A_SLEEP},
  {"miss", "想你了", A_PET},          {"hug", "抱抱", A_HUG},
  {"happy", "好开心", A_HAPPY},       {"sad", "有点难过", A_SAD},
  {"angry", "哼", A_ANGRY},           {"idle", "在发呆", A_IDLE},
};
static const ActInfo* find_act(const char* a) {
  if (a) for (auto& x : ACTS) if (!strcmp(x.act, a)) return &x;
  return nullptr;
}
Anim act_anim(const char* a) { const ActInfo* x = find_act(a); return x ? x->anim : A_IDLE; }
const char* act_label(const char* a) { const ActInfo* x = find_act(a); return x ? x->label : "在发呆"; }

void presence_set(Presence& p, const char* mode, const char* act, const char* label,
                  uint32_t since, uint32_t until) {
  p = Presence();
  p.since = since;
  if (!mode || strcmp(mode, "sync") != 0) return;  // free (or garbage) -> free
  p.sync = true;
  const char* a = find_act(act) ? act : "idle";
  strncpy(p.act, a, sizeof p.act - 1);
  const char* l = (label && *label) ? label : act_label(a);
  // keep a whole UTF-8 sequence when truncating
  size_t n = strlen(l);
  if (n > sizeof p.label - 1) {
    n = sizeof p.label - 1;
    while (n && ((uint8_t)l[n] & 0xC0) == 0x80) n--;
  }
  memcpy(p.label, l, n);
  p.label[n] = 0;
  p.until = until;
}

bool presence_expired(const Presence& p, uint32_t now, bool synced) {
  return p.sync && p.until && synced && now >= p.until;
}

// ---------- gestures ----------
BtnEv BtnFsm::update(bool pressed, uint32_t now, bool dbl, uint32_t hold_ms, uint32_t dbl_ms) {
  if (pressed) {
    if (!down) { down = true; held = false; t_down = now; return B_NONE; }
    if (!held && now - t_down >= hold_ms) { held = true; clicks = 0; return B_HOLD; }
    return B_NONE;
  }
  if (down) {
    down = false; t_up = now;
    if (held) { held = false; return B_HOLD_END; }
    if (!dbl) return B_CLICK;
    if (++clicks >= 2) { clicks = 0; return B_DOUBLE; }
    return B_NONE;
  }
  if (clicks == 1 && now - t_up >= dbl_ms) { clicks = 0; return B_CLICK; }
  return B_NONE;
}

MotionEv MotionFsm::update(uint32_t now, float g) {
  if (g >= poke_g) {
    if (!active) { active = true; fired = false; t_start = now; peak = 0; }
    t_last_high = now;
    if (g > peak) peak = g;
    if (!fired && peak > dizzy_g && now - t_start >= dizzy_ms) { fired = true; return M_DIZZY; }
    return M_NONE;
  }
  if (active && now - t_last_high > 150) {   // episode over
    active = false;
    if (!fired && t_last_high - t_start < dizzy_ms && (!cooling || (int32_t)(now - t_cool) >= 0)) {
      cooling = true;
      t_cool = now + cooldown_ms;
      return M_POKE;
    }
  }
  return M_NONE;
}

// ---------- low battery ----------
LowBattEv LowBattFsm::update(uint32_t now, int pct, bool charging) {
  if (charging || pct < 0 || pct >= clear_pct) {
    streak = 0;
    active = false;
    return LB_NONE;
  }
  if (!active) {
    if (pct <= low_pct) {
      if (++streak >= 2) {
        active = true;
        next_remind = now + remind_ms;
        return LB_ENTER;
      }
    } else {
      streak = 0;
    }
    return LB_NONE;
  }
  if ((int32_t)(now - next_remind) >= 0) {
    next_remind = now + remind_ms;
    return LB_REMIND;
  }
  return LB_NONE;
}

// ---------- portal / OTA validation ----------
bool is_placeholder_cred(const char* s) {
  if (!s || !*s) return true;
  static const char* const PH[] = {
    "your-ssid", "your-password", "your-mqtt-user", "your-mqtt-pass",
    "xxxxxxxx.s1.eu.hivemq.cloud", "your-push-token"
  };
  for (const char* p : PH) if (!strcmp(s, p)) return true;
  return false;
}

bool valid_ota_url(const char* url) {
  if (!url) return false;
  size_t off = 0;
  if (!strncmp(url, "https://", 8)) off = 8;
  else if (!strncmp(url, "http://", 7)) off = 7;
  else return false;
  size_t len = strlen(url);
  if (len <= off || len > 255) return false;
  if (url[off] == '/' || url[off] == '?' || url[off] == '#') return false;
  for (size_t i = 0; i < len; i++) {
    uint8_t c = (uint8_t)url[i];
    if (c <= 0x20 || c >= 0x7F) return false;
  }
  return true;
}

std::string html_escape(const char* s) {
  std::string out;
  if (!s) return out;
  for (; *s; ++s) {
    switch (*s) {
      case '&':  out += "&amp;";  break;
      case '<':  out += "&lt;";   break;
      case '>':  out += "&gt;";   break;
      case '"':  out += "&quot;"; break;
      case '\'': out += "&#39;";  break;
      default:   out += *s;       break;
    }
  }
  return out;
}

bool topic_match(const char* pattern, const char* suffix) {
  if (!pattern || !suffix) return false;
  size_t plen = strlen(pattern);
  if (plen >= 2 && pattern[plen - 2] == '/' && pattern[plen - 1] == '#') {
    return strncmp(suffix, pattern, plen - 1) == 0;
  }
  return strcmp(pattern, suffix) == 0;
}

PushTarget parse_push_config(const char* raw) {
  PushTarget t;
  if (!raw) return t;
  while (*raw == ' ' || *raw == '\t' || *raw == '\r' || *raw == '\n') raw++;
  size_t len = strlen(raw);
  while (len && (raw[len - 1] == ' ' || raw[len - 1] == '\t' || raw[len - 1] == '\r' || raw[len - 1] == '\n')) len--;
  if (!len || len > 240) return t;
  std::string s(raw, len);
  if (is_placeholder_cred(s.c_str())) return t;
  // Reject whitespace/control chars
  for (unsigned char c : s) if (c <= 0x20 || c >= 0x7F) return t;

  if (!strncmp(s.c_str(), "https://", 8) || !strncmp(s.c_str(), "http://", 7)) {
    if (!valid_ota_url(s.c_str())) return t;
    if (s.find("sctapi.ftqq.com") != std::string::npos) {
      t.kind = PUSH_SERVERCHAN;
      t.endpoint = s;
    } else {
      t.kind = PUSH_WEBHOOK;
      t.endpoint = s;
    }
    return t;
  }
  // Server酱 SendKey starts with "SCT" (e.g. SCT123456T...)
  if (s.size() >= 8 && !strncmp(s.c_str(), "SCT", 3)) {
    t.kind = PUSH_SERVERCHAN;
    t.endpoint = "https://sctapi.ftqq.com/" + s + ".send";
    return t;
  }
  // PushPlus token (plain alphanumeric/dash/underscore, >= 8 chars)
  if (s.size() >= 8) {
    for (unsigned char c : s) {
      bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                (c >= '0' && c <= '9') || c == '_' || c == '-';
      if (!ok) return t;
    }
    t.kind = PUSH_PUSHPLUS;
    t.endpoint = "https://www.pushplus.plus/send";
    t.token = s;
    return t;
  }
  return t;
}

}  // namespace core
