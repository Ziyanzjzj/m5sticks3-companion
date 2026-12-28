// Pure companion logic: no Arduino deps, compiled by both the firmware and
// host tests (test/host/run.sh). Contract: docs/07-companion-protocol.md
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string>
#include <vector>
#include <memory>

namespace core {

// ---------- avatar animations (§4) ----------
enum Anim : uint8_t { A_IDLE, A_WALK, A_HAPPY, A_SAD, A_SLEEP, A_ANGRY, A_EAT,
                      A_WAG, A_SIT, A_HEADPHONE, A_CODING, A_PET,
                      A_WORK, A_GAME, A_TIRED, A_MOVIE, A_WORKOUT, A_DRINK, A_HUG,
                      A_DRIVE, A_HUNGRY, A_XMAS,
                      A_COUNT };
const char* anim_name(Anim a);

// ---------- message id (§1) ----------
// "<prefix>_<base36 ms>_<4 base36 random>"
std::string make_msg_id(char prefix, uint64_t ms, uint32_t rnd);
// Accept only [A-Za-z0-9_-], 1..23 chars (ids are echoed into JSON unescaped).
bool valid_id(const char* id);

// ---------- scheduled messages (§3.1) ----------
inline bool msg_visible(uint32_t show_at, uint32_t now, bool synced) {
  return show_at == 0 || (synced && now >= show_at);
}

// ---------- WUF2 frame (§3.3) ----------
constexpr size_t WUF2_HDR = 36;
constexpr size_t WUF2_MAX_SAMPLES = 1024;
struct Wuf2 {
  uint16_t sr, seq, total;
  uint8_t ch, bits;
  char id[25];
  const uint8_t* pcm;   // int16 LE (may be unaligned)
  size_t n;             // samples
};
bool wuf2_parse(const uint8_t* p, size_t len, Wuf2& out);
size_t wuf2_build(uint8_t* out, size_t cap, uint16_t sr, uint16_t seq,
                  uint16_t total, const char* id, const int16_t* pcm, size_t n);

// Big-buffer allocator for voice assembly (device: PSRAM). Defaults to malloc.
extern void* (*big_alloc)(size_t);
struct BigFree { void operator()(void* p) const; };

constexpr uint16_t VOICE_MAX_CHUNKS = 320;   // 20 s @ 16 kHz = 313
inline bool valid_sr(uint32_t sr) { return sr == 8000 || sr == 16000; }

// Reassembles one voice message from meta + out-of-order chunks (§3.2) into
// one buffer of total*1024 samples (slot per seq); finish() compacts in place.
struct VoiceAsm {
  std::string id;
  bool has_meta = false;
  uint32_t dur_ms = 0, ts = 0, show_at = 0;
  uint16_t sr = 8000, total = 0;
  std::unique_ptr<int16_t[], BigFree> buf;
  std::vector<uint16_t> len;   // samples per seq; 0xFFFF = missing
  uint16_t n_got = 0;
  uint32_t last_ms = 0;
  bool oom = false;

  void meta(uint32_t dur, uint16_t sr_, uint16_t chunks_, uint32_t ts_, uint32_t show_at_, uint32_t now);
  void chunk(const Wuf2& w, uint32_t now);  // duplicates ignored
  bool complete() const { return has_meta && total > 0 && n_got >= total; }
  bool timed_out(uint32_t now, uint32_t timeout_ms) const { return now - last_ms >= timeout_ms; }
  // Concatenate in seq order (in place), missing chunks -> silence of the
  // typical chunk size. Returns sample count; data at buf.get(). Call once.
  size_t finish(bool& partial);
 private:
  bool alloc(uint16_t t);
};

struct VoiceAssembler {
  static constexpr size_t MAX = 3;
  std::vector<VoiceAsm> slots;
  VoiceAsm& get(const char* id, uint32_t now);   // create if missing (evict oldest)
  // Returns index of a finished assembly (complete or timed out), or -1.
  int ready(uint32_t now, uint32_t timeout_ms) const;
  void drop(int i) { slots.erase(slots.begin() + i); }
};

// ---------- events (§6) ----------
enum EvType : uint8_t { EV_BOOT, EV_PAT, EV_FEED, EV_PLAY, EV_POKE, EV_DIZZY, EV_MISS_YOU,
                        EV_READ, EV_PLAYED, EV_VOICE_SENT, EV_REPLY_SENT, EV_SLEEP, EV_WAKE,
                        EV_LOW_BATTERY, EV_COUNT };
const char* ev_name(uint8_t t);

struct Event {          // 64 B, persisted verbatim
  uint32_t seq, ts;
  uint32_t num;         // dur_ms
  uint8_t type, _pad[3];
  char s1[24];          // id / item / fw
  char s2[24];          // reply text
};
static_assert(sizeof(Event) == 64, "Event layout is persisted");

// JSON: {"seq":..,"ts":..,"type":"..","data":{..}}
size_t event_json(const Event& e, char* out, size_t cap);

struct EventRing {
  static constexpr uint32_t N = 512;
  Event slots[N];
  uint32_t last_seq = 0;
  void clear();
  void rebuild();                       // after slots loaded from storage
  // Returns slot index written (for persisting).
  uint32_t add(uint8_t type, uint32_t ts, const char* s1 = "", const char* s2 = "", uint32_t num = 0);
  const Event& at_slot(uint32_t i) const { return slots[i]; }
  // Events with seq > since in ascending order, at most max. upto = last seq returned
  // (or last_seq if none). more = events remain after this batch.
  int page(uint32_t since, Event* out, int max, uint32_t& upto, bool& more) const;
};

// ---------- stats (§8.4) ----------
struct Stats {
  float food = 80, mood = 80, energy = 80, love = 80;
  uint32_t idle_s = 0;  // seconds since last interaction
};
constexpr float STAT_MIN = 5, STAT_MAX = 100;
void stats_clamp(Stats& s);
void stats_decay(Stats& s, uint32_t dt_s, bool asleep);
void stats_add(Stats& s, float food, float mood, float energy, float love);
// Seconds of offline time to catch up: from saved_ts to boot time, clamped to [0, 48 h].
uint32_t catchup_seconds(uint32_t now_ts, uint32_t uptime_s, uint32_t saved_ts);

// ---------- presence (§4) ----------
struct Presence {
  bool sync = false;
  char act[12] = "";
  char label[64] = "";
  uint32_t since = 0, until = 0;
};
Anim act_anim(const char* act);           // unknown -> idle (SIT)
const char* act_label(const char* act);   // default label
// Parse helper already done by caller (ArduinoJson); this sanitises.
void presence_set(Presence& p, const char* mode, const char* act, const char* label,
                  uint32_t since, uint32_t until);
bool presence_expired(const Presence& p, uint32_t now, bool synced);

// ---------- input gestures ----------
enum BtnEv : uint8_t { B_NONE, B_CLICK, B_DOUBLE, B_HOLD, B_HOLD_END };
struct BtnFsm {
  bool down = false, held = false;
  uint8_t clicks = 0;
  uint32_t t_down = 0, t_up = 0;
  // dbl: wait for a possible second click before emitting B_CLICK.
  BtnEv update(bool pressed, uint32_t now, bool dbl, uint32_t hold_ms, uint32_t dbl_ms);
  void reset() { down = held = false; clicks = 0; }
};

enum MotionEv : uint8_t { M_NONE, M_POKE, M_DIZZY };
struct MotionFsm {
  float poke_g, dizzy_g; uint32_t dizzy_ms, cooldown_ms;
  bool active = false, fired = false, cooling = false;
  uint32_t t_start = 0, t_last_high = 0, hi_start = 0, t_cool = 0;
  float peak = 0;
  MotionFsm(float p = 1.4f, float d = 2.2f, uint32_t dm = 300, uint32_t cd = 2000)
      : poke_g(p), dizzy_g(d), dizzy_ms(dm), cooldown_ms(cd) {}
  MotionEv update(uint32_t now, float mag_g);
};

// ---------- low-battery monitor ----------
enum LowBattEv : uint8_t { LB_NONE, LB_ENTER, LB_REMIND };
struct LowBattFsm {
  uint8_t low_pct, clear_pct;
  uint32_t remind_ms;
  uint8_t streak = 0;
  bool active = false;
  uint32_t next_remind = 0;
  LowBattFsm(uint8_t low = 15, uint8_t clr = 20, uint32_t rem = 900000)
      : low_pct(low), clear_pct(clr), remind_ms(rem) {}
  LowBattEv update(uint32_t now, int pct, bool charging);
};

// ---------- portal / OTA / push validation helpers ----------
bool is_placeholder_cred(const char* s);
bool valid_ota_url(const char* url);
std::string html_escape(const char* s);
// Match MQTT topic suffix against subscription pattern (exact or trailing "/#").
bool topic_match(const char* pattern, const char* suffix);

enum PushKind : uint8_t { PUSH_NONE, PUSH_PUSHPLUS, PUSH_SERVERCHAN, PUSH_WEBHOOK };
struct PushTarget {
  PushKind kind = PUSH_NONE;
  std::string endpoint;  // full HTTP(S) URL to POST to
  std::string token;     // PushPlus token (when kind == PUSH_PUSHPLUS)
};
PushTarget parse_push_config(const char* raw);

}  // namespace core
