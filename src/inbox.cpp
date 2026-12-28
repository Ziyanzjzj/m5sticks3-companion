// Messages: inbox/voice/receipt topics, WUF2 assembly, scheduled show_at,
// voice playback, device recording + quick replies. Contract §3, §8.1-8.3.
#include "app.h"
#include "audio.h"
#include "config.h"
#include "net.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <esp_random.h>
#include <atomic>
#include <deque>
#include <string.h>

namespace inbox {

namespace {
void tick_finish();
core::VoiceAssembler g_asm;

// playback
char g_play_id[24] = "";
uint32_t g_play_off = 0, g_play_total = 0, g_play_start = 0, g_play_dur = 1;
uint16_t g_play_sr = 8000;

// recording (16 kHz, <= 20 s, PSRAM buffer filled by the audio task)
constexpr uint32_t REC_CAP = VOICE_REC_SR * VOICE_MAX_MS / 1000;
int16_t* g_rec = nullptr;
std::atomic<uint32_t> g_rec_n{0};
std::atomic<bool> g_rec_on{false};      // UI "recording" (button held)
std::atomic<bool> g_rec_accept{false};  // callback stores chunks (incl. tail after release)
bool g_rec_finishing = false;
uint32_t g_rec_start = 0;               // press-down time (hold detection - UI_HOLD_MS)

// outgoing voice stream (either live from g_rec, or backfilled from LittleFS)
bool g_sending = false;
bool g_send_from_file = false;
char g_send_id[24];
uint32_t g_send_n = 0;
uint32_t g_send_dur = 0;
uint16_t g_send_sr = VOICE_REC_SR;
uint16_t g_send_seq = 0, g_send_total = 0;
uint32_t g_last_chunk_ms = 0;
uint32_t g_next_sync_ms = 0;
std::deque<std::string> g_sync_q;  // un-acked F_OUT ids queued for inbox/req backfill

// Retained cloud mailbox cleanup queue (clears mb/to/<id> and mb/to/<id>/<seq> after local store)
struct MbClear { char id[24]; uint16_t next; uint16_t total; bool meta_done; };
std::deque<MbClear> g_mb_clear;
uint32_t g_last_clear_ms = 0;

void queue_mb_clear(const char* id, uint16_t chunks) {
  if (!core::valid_id(id)) return;
  for (auto& c : g_mb_clear) {
    if (!strcmp(c.id, id)) { if (chunks > c.total) c.total = chunks; return; }
  }
  MbClear c = {};
  strncpy(c.id, id, sizeof c.id - 1);
  c.total = chunks;
  g_mb_clear.push_back(c);
}

void tick_mb_clear() {
  if (g_mb_clear.empty() || !net::connected() || !net::outbox_empty()) return;
  uint32_t now = millis();
  if (now - g_last_clear_ms < 25) return;
  MbClear& c = g_mb_clear.front();
  char t[64];
  if (!c.meta_done) {
    snprintf(t, sizeof t, "%s%s", T_MB_TO_PFX, c.id);
    if (!net::publish(t, nullptr, 0, true)) return;
    c.meta_done = true;
    g_last_clear_ms = now;
  } else if (c.next < c.total) {
    snprintf(t, sizeof t, "%s%s/%u", T_MB_TO_PFX, c.id, (unsigned)c.next);
    if (!net::publish(t, nullptr, 0, true)) return;
    c.next++;
    g_last_clear_ms = now;
  }
  if (c.meta_done && c.next >= c.total) g_mb_clear.pop_front();
}

void receipt(const char* id, const char* status) {
  char b[128], mb[64];
  snprintf(b, sizeof b, "{\"id\":\"%s\",\"status\":\"%s\",\"ts\":%u}", id, status,
           (unsigned)pet::now_ts());
  net::post(T_RECEIPT, b);
  // Mirror to retained cloud mailbox so phone sees delivered/read/played even after device powers off
  snprintf(mb, sizeof mb, "%s%s", T_MB_RCPT_PFX, id);
  net::post(mb, b, true);
}

bool visible(const store::Msg& m) {
  return (m.flags & store::F_OUT) || core::msg_visible(m.show_at, pet::now_ts(), pet::time_synced());
}

std::string new_id() {
  uint64_t ms = pet::time_synced() ? (uint64_t)pet::now_ts() * 1000 + millis() % 1000 : millis();
  return core::make_msg_id('d', ms, esp_random());
}

// Store a new incoming message; notify now unless scheduled for later.
void accept(store::Msg& m) {
  store::Msg* s = store::add(m);
  if (visible(*s)) s->flags |= store::F_SHOWN;
  bool shown = s->flags & store::F_SHOWN;
  store::save();
  receipt(m.id, "delivered");
  pet::msg_received();
  if (shown) ui::notify_new();
  net::status_now();
}

void on_inbox(const uint8_t* p, size_t n) {
  JsonDocument d;
  if (deserializeJson(d, p, n)) return;
  const char* id = d["id"] | "";
  const char* type = d["type"] | "";
  if (!core::valid_id(id)) return;
  Serial.printf("[inbox] meta %s %s\n", id, type);
  if (store::find(id)) {
    receipt(id, "delivered");
    queue_mb_clear(id, !strcmp(type, "voice") ? (uint16_t)(d["chunks"] | 0) : 0);
    return;
  }   // QoS1 / retained redelivery
  uint32_t ts = d["ts"] | 0u;
  if (!ts) ts = pet::now_ts();
  uint32_t show_at = d["show_at"] | 0u;
  if (!strcmp(type, "voice")) {
    uint16_t chunks = d["chunks"] | 0;
    if (chunks > core::VOICE_MAX_CHUNKS) return;
    g_asm.get(id, millis()).meta(d["dur_ms"] | 0u, d["sr"] | 8000, chunks, ts, show_at, millis());
    return;
  }
  if (strcmp(type, "text")) return;
  store::Msg m = {};
  strncpy(m.id, id, sizeof m.id - 1);
  m.type = store::T_TEXT;
  m.ts = ts;
  m.show_at = show_at;
  const char* t = d["text"] | "";
  size_t len = strlen(t);
  if (len > sizeof m.text - 1) {           // cut on a UTF-8 boundary
    len = sizeof m.text - 1;
    while (len && ((uint8_t)t[len] & 0xC0) == 0x80) len--;
  }
  memcpy(m.text, t, len);
  accept(m);
  queue_mb_clear(id, 0);
}

void on_voice(const uint8_t* p, size_t n) {
  core::Wuf2 w;
  if (!core::wuf2_parse(p, n, w) || w.total > core::VOICE_MAX_CHUNKS) return;
  if (store::find(w.id)) { queue_mb_clear(w.id, w.total); return; }   // late duplicate
  g_asm.get(w.id, millis()).chunk(w, millis());
}

void on_mb_to(const uint8_t* p, size_t n) {
  if (!p || n == 0) return;  // empty payload = retained slot cleared
  if (p[0] == '{') on_inbox(p, n);
  else if (n >= 4 && !memcmp(p, "WUF2", 4)) on_voice(p, n);
}

void on_receipt(const uint8_t* p, size_t n) {
  JsonDocument d;
  if (deserializeJson(d, p, n)) return;
  store::Msg* m = store::find(d["id"] | "");
  const char* st = d["status"] | "";
  if (!m || !(m->flags & store::F_OUT)) return;
  if (!strcmp(st, "read") || !strcmp(st, "played")) {
    m->flags |= store::F_READ;
    store::save();
  }
}

void finish_voice(uint32_t now) {
  int i = g_asm.ready(now, VOICE_ASM_TIMEOUT_MS);
  if (i < 0) return;
  core::VoiceAsm& a = g_asm.slots[i];
  bool partial = false;
  size_t n = a.finish(partial);          // compacts in place, no copy
  store::Msg m = {};
  strncpy(m.id, a.id.c_str(), sizeof m.id - 1);
  m.type = store::T_VOICE;
  m.sr = core::valid_sr(a.sr) ? a.sr : 8000;
  m.ts = a.has_meta && a.ts ? a.ts : pet::now_ts();
  m.show_at = a.has_meta ? a.show_at : 0;
  m.dur_ms = (uint32_t)((uint64_t)n * 1000 / m.sr);
  if (partial) m.flags |= store::F_PARTIAL;
  Serial.printf("[inbox] voice %s done: %u/%u chunks, %u ms%s%s\n", m.id, a.n_got, a.total,
                (unsigned)m.dur_ms, partial ? " PARTIAL" : "", a.oom ? " OOM" : "");
  bool ok = n && store::voice_write(m, a.buf.get(), n);
  uint16_t clear_chunks = a.total;
  g_asm.drop(i);
  if (!ok) {
    // still acknowledge (contract has no failure receipt); show a placeholder
    Serial.println("[inbox] voice store failed");
    m.type = store::T_TEXT;
    m.flags |= store::F_PARTIAL;
    strcpy(m.text, "[语音存储失败]");
  }
  accept(m);
  queue_mb_clear(m.id, clear_chunks);
}

void tick_scheduled() {
  bool changed = false;
  for (int i = 0; i < store::count(); i++) {
    store::Msg& m = store::at(i);
    if ((m.flags & (store::F_OUT | store::F_SHOWN)) || !visible(m)) continue;
    m.flags |= store::F_SHOWN;
    changed = true;
  }
  if (changed) { store::save(); ui::notify_new(); net::status_now(); }
}

void tick_play() {
  if (!g_play_id[0]) return;
  store::Msg* m = store::find(g_play_id);
  if (!m || audio::mode() == audio::MODE_RECORDING) { g_play_id[0] = 0; return; }
  static int16_t buf[1024];
  while (g_play_off < g_play_total) {
    uint32_t n = min<uint32_t>(1024, g_play_total - g_play_off);
    n = store::voice_read(*m, g_play_off, buf, n);
    if (!n) { g_play_total = g_play_off; break; }
    if (!audio::enqueue_play(buf, n, g_play_sr)) break;   // queue full: retry next tick
    g_play_off += n;
  }
  if (g_play_off >= g_play_total && !audio::is_playing() && millis() - g_play_start > 300) {
    if (!(m->flags & (store::F_OUT | store::F_READ))) {
      m->flags |= store::F_READ;
      store::save();
      receipt(m->id, "played");
      pet::event(core::EV_PLAYED, m->id, "", m->dur_ms);
      pet::msg_consumed();
      net::status_now();
    }
    g_play_id[0] = 0;
  }
}

void tick_send() {
  if (!g_sending || !net::connected() || !net::outbox_empty()) return;
  // Pace QoS0 WUF2 chunks to ~22 pkt/s (45 ms/chunk) so EMQX Cloud Serverless & mobile WSS
  // never drop packets during bursts (prevents "部分丢失" partial clips).
  uint32_t now = millis();
  if (now - g_last_chunk_ms < 45) return;
  static uint8_t buf[core::WUF2_HDR + 2048];
  static int16_t fbuf[1024];
  store::Msg* fm = g_send_from_file ? store::find(g_send_id) : nullptr;
  if (g_send_from_file && (!fm || !(fm->flags & store::F_FILE))) {
    g_sending = false;
    g_send_from_file = false;
    return;
  }
  if (g_send_seq < g_send_total) {
    uint32_t off = (uint32_t)g_send_seq * 1024;
    uint32_t n = min<uint32_t>(1024, g_send_n - off);
    const int16_t* pcm = g_rec + off;
    if (g_send_from_file) {
      n = store::voice_read(*fm, off, fbuf, n);
      if (!n) { g_send_seq = g_send_total; }
      pcm = fbuf;
    }
    if (g_send_seq < g_send_total) {
      size_t len = core::wuf2_build(buf, sizeof buf, g_send_sr, g_send_seq, g_send_total,
                                    g_send_id, pcm, n);
      char mb_t[64];
      snprintf(mb_t, sizeof mb_t, "%s%s/%u", T_MB_FROM_PFX, g_send_id, (unsigned)g_send_seq);
      // Retain in EMQX cloud mailbox so phone can fetch even if device powers off right after sending!
      if (!net::publish(mb_t, buf, len, true)) return;
      g_last_chunk_ms = now;
      g_send_seq++;
    }
  }
  if (g_send_seq >= g_send_total) {
    bool live = !g_send_from_file;
    Serial.printf("[inbox] voice %s %s (%u chunks)\n", g_send_id,
                  live ? "sent" : "backfilled", g_send_total);
    g_sending = false;
    g_send_from_file = false;
    g_next_sync_ms = now + 200;
    if (live) {
      // Fire push notification AFTER all chunks are safely retained on EMQX!
      char title[64];
      snprintf(title, sizeof title, "🎙 小分身发来语音（%u秒）",
               (unsigned)max<uint32_t>(1, (g_send_dur + 500) / 1000));
      push::notify(title, "语音已存云端，点开小分身即可直接收听～");
      ui::toast("语音已送达云端", 2000);
    }
  }
}

void on_inbox_req(const uint8_t*, size_t) {
  int queued = 0;
  for (int i = 0; i < store::count(); i++) {
    const store::Msg& m = store::at(i);
    if (!(m.flags & store::F_OUT) || (m.flags & store::F_READ)) continue;
    if (m.type == store::T_VOICE && (!(m.flags & store::F_FILE) || m.vbytes == 0)) continue;
    if (g_sending && !strcmp(g_send_id, m.id)) continue;
    bool dup = false;
    for (const auto& q : g_sync_q) if (q == m.id) { dup = true; break; }
    if (!dup) { g_sync_q.push_back(m.id); queued++; }
  }
  Serial.printf("[inbox] inbox/req -> queued %d un-acked msgs\n", queued);
}

void tick_sync() {
  if (g_sending || g_rec_on || g_rec_finishing || g_sync_q.empty() ||
      !net::connected() || !net::outbox_empty() || (int32_t)(millis() - g_next_sync_ms) < 0) return;
  std::string id = g_sync_q.front();
  g_sync_q.pop_front();
  store::Msg* m = store::find(id.c_str());
  if (!m || !(m->flags & store::F_OUT) || (m->flags & store::F_READ)) return;
  if (m->type == store::T_TEXT) {
    JsonDocument d;
    d["id"] = m->id;
    d["type"] = "text";
    d["text"] = m->text;
    d["ts"] = m->ts;
    d["show_at"] = 0;
    std::string s;
    serializeJson(d, s);
    char mb_t[64];
    snprintf(mb_t, sizeof mb_t, "%s%s", T_MB_FROM_PFX, m->id);
    net::post(mb_t, s, true);
  } else if (m->type == store::T_VOICE && (m->flags & store::F_FILE) && m->vbytes > 0) {
    strncpy(g_send_id, m->id, sizeof g_send_id - 1);
    g_send_id[sizeof g_send_id - 1] = 0;
    g_send_n = m->vbytes / 2;
    g_send_dur = m->dur_ms;
    g_send_sr = core::valid_sr(m->sr) ? m->sr : VOICE_REC_SR;
    g_send_total = (g_send_n + 1023) / 1024;
    g_send_seq = 0;
    g_send_from_file = true;
    g_sending = true;
    JsonDocument d;
    d["id"] = m->id;
    d["type"] = "voice";
    d["dur_ms"] = m->dur_ms;
    d["sr"] = g_send_sr;
    d["chunks"] = g_send_total;
    d["ts"] = m->ts;
    d["show_at"] = 0;
    std::string s;
    serializeJson(d, s);
    char mb_t[64];
    snprintf(mb_t, sizeof mb_t, "%s%s", T_MB_FROM_PFX, m->id);
    net::post(mb_t, s, true);
  }
}

store::Msg* add_sent(const char* id, uint8_t type, const char* text, uint32_t dur) {
  store::Msg m = {};
  strncpy(m.id, id, sizeof m.id - 1);
  m.type = type;
  m.flags = store::F_OUT | store::F_SHOWN;
  m.ts = pet::now_ts();
  m.dur_ms = dur;
  m.sr = VOICE_REC_SR;
  strncpy(m.text, text, sizeof m.text - 1);
  store::Msg* s = store::add(m);
  store::save();
  return s;
}
}  // namespace

// ---------- public ----------
void begin() {
  core::big_alloc = ps_malloc;   // voice assembly buffers live in PSRAM
  g_rec = (int16_t*)ps_malloc(REC_CAP * sizeof(int16_t));
  audio::on_record_chunk([](const int16_t* pcm, size_t n) {
    if (!g_rec_accept.load() || !g_rec) return;
    uint32_t k = g_rec_n.load();
    size_t m = min<size_t>(n, REC_CAP - k);
    memcpy(g_rec + k, pcm, m * sizeof(int16_t));
    g_rec_n.store(k + m);
  });
  net::on(T_INBOX_TO, on_inbox);
  net::on(T_VOICE_TO, on_voice);
  net::on(T_MB_TO_SUB, on_mb_to);
  net::on(T_RECEIPT_TO, on_receipt);
  net::on(T_INBOX_REQ, on_inbox_req);
}

void tick() {
  uint32_t now = millis();
  finish_voice(now);
  static uint32_t last = 0;
  if (now - last >= 1000) { last = now; tick_scheduled(); }
  tick_play();
  if (g_rec_on && (g_rec_n.load() >= REC_CAP || now - g_rec_start >= VOICE_MAX_MS + UI_HOLD_MS + 500)) rec_finish();
  tick_finish();
  tick_sync();
  tick_send();
  tick_mb_clear();
}

int unread() {
  int n = 0;
  for (int i = 0; i < store::count(); i++) {
    const store::Msg& m = store::at(i);
    if (!(m.flags & (store::F_OUT | store::F_READ)) && visible(m)) n++;
  }
  return n;
}

int list(store::Msg** out, int max) {
  int n = 0;
  for (int i = store::count() - 1; i >= 0 && n < max; i--)
    if (visible(store::at(i))) out[n++] = &store::at(i);
  return n;
}

store::Msg* oldest_unread() {
  for (int i = 0; i < store::count(); i++) {
    store::Msg& m = store::at(i);
    if (!(m.flags & (store::F_OUT | store::F_READ)) && visible(m)) return &m;
  }
  return nullptr;
}

store::Msg* older_than(const store::Msg* cur) {
  int i = cur ? (int)(cur - &store::at(0)) : store::count();
  for (i--; i >= 0; i--) if (visible(store::at(i))) return &store::at(i);
  return nullptr;
}

void open(store::Msg* m) {
  if (!m || m->type != store::T_TEXT || (m->flags & (store::F_OUT | store::F_READ))) return;
  m->flags |= store::F_READ;
  store::save();
  receipt(m->id, "read");
  pet::event(core::EV_READ, m->id);
  pet::msg_consumed();
  net::status_now();
}

void toggle_play(store::Msg* m) {
  if (!m || m->type != store::T_VOICE) return;
  if (is_playing(m)) { stop_play(); return; }
  if (!(m->flags & store::F_FILE)) return;     // outgoing voice: not kept
  stop_play();
  strncpy(g_play_id, m->id, sizeof g_play_id - 1);
  g_play_off = 0;
  g_play_total = m->vbytes / 2;
  g_play_sr = m->sr ? m->sr : 8000;
  g_play_start = millis();
  g_play_dur = m->dur_ms ? m->dur_ms : 1;
}

void stop_play() {
  if (!g_play_id[0]) return;
  g_play_id[0] = 0;
  audio::stop_play();
}

bool is_playing(const store::Msg* m) { return m && g_play_id[0] && !strcmp(m->id, g_play_id); }

float play_progress() {
  if (!g_play_id[0]) return 0;
  float p = (millis() - g_play_start) / (float)g_play_dur;
  return p > 1 ? 1 : p;
}

void send_reply(const char* text) {
  std::string id = new_id();
  JsonDocument d;
  d["id"] = id;
  d["type"] = "text";
  d["text"] = text;
  d["ts"] = pet::now_ts();
  d["show_at"] = 0;
  std::string s;
  serializeJson(d, s);
  char mb_t[64];
  snprintf(mb_t, sizeof mb_t, "%s%s", T_MB_FROM_PFX, id.c_str());
  net::post(mb_t, s, true);   // retained cloud mailbox (survives immediate power-off!)
  add_sent(id.c_str(), store::T_TEXT, text, 0);
  pet::event(core::EV_REPLY_SENT, id.c_str(), text);
  pet::interacted();
  char body[160];
  snprintf(body, sizeof body, "「%s」", text);
  push::notify("💬 小分身发来消息", body);
  ui::toast("已发送", 2000);
}

bool rec_start() {
  if (g_sending && g_send_from_file) {
    // Pause file backfill so user can record immediately
    g_sync_q.push_front(g_send_id);
    g_sending = false;
    g_send_from_file = false;
  }
  if (g_sending || g_rec_on || g_rec_finishing || !g_rec) {
    if (g_sending) ui::toast("上一条还在发送", 2000);
    return false;
  }
  stop_play();
  g_rec_n = 0;
  g_rec_accept = true;
  g_rec_on = true;
  g_rec_start = millis() - UI_HOLD_MS;   // count from press-down (hold fired at 600 ms)
  audio::start_record_stream(VOICE_REC_SR);
  return true;
}

// Button released (or 20 s cap): cancel if the whole press was < 1 s,
// otherwise let the audio task flush the tail, then send (tick_finish).
void rec_finish() {
  if (!g_rec_on) return;
  g_rec_on = false;
  audio::stop_record_stream();
  if (millis() - g_rec_start < VOICE_MIN_MS) {
    g_rec_accept = false;
    ui::toast("太短了，已取消", 2000);
    return;
  }
  g_rec_finishing = true;
}

namespace {
void tick_finish() {
  if (!g_rec_finishing || audio::recording_busy()) return;
  g_rec_finishing = false;
  g_rec_accept = false;
  uint32_t n = g_rec_n.load();
  if (n < VOICE_REC_SR / 4) { ui::toast("没录到声音", 2000); return; }
  // Gentle software AGC: ES8311 PGA gain defaults low in M5Unified, so boost quiet speech clearly.
  int32_t peak = 0;
  for (uint32_t i = 0; i < n; i++) {
    int32_t v = g_rec[i] < 0 ? -(int32_t)g_rec[i] : (int32_t)g_rec[i];
    if (v > peak) peak = v;
  }
  if (peak > 40 && peak < 20000) {
    float gain = 22000.0f / (float)peak;
    if (gain > 8.0f) gain = 8.0f;
    for (uint32_t i = 0; i < n; i++) {
      int32_t s = (int32_t)(g_rec[i] * gain);
      if (s > 32767) s = 32767;
      else if (s < -32768) s = -32768;
      g_rec[i] = (int16_t)s;
    }
  }
  Serial.printf("[inbox] rec peak=%ld samples=%u\n", (long)peak, (unsigned)n);
  std::string id = new_id();
  strncpy(g_send_id, id.c_str(), sizeof g_send_id - 1);
  g_send_id[sizeof g_send_id - 1] = 0;
  g_send_n = n;
  g_send_sr = VOICE_REC_SR;
  g_send_total = (n + 1023) / 1024;
  g_send_seq = 0;
  g_send_from_file = false;
  g_sending = true;
  uint32_t dur = n * 1000ULL / VOICE_REC_SR;
  g_send_dur = dur;
  JsonDocument d;
  d["id"] = id;
  d["type"] = "voice";
  d["dur_ms"] = dur;
  d["sr"] = VOICE_REC_SR;
  d["chunks"] = g_send_total;
  d["ts"] = pet::now_ts();
  d["show_at"] = 0;
  std::string s;
  serializeJson(d, s);
  char mb_t[64];
  snprintf(mb_t, sizeof mb_t, "%s%s", T_MB_FROM_PFX, g_send_id);
  net::post(mb_t, s, true);   // retained cloud mailbox
  store::Msg* saved = add_sent(g_send_id, store::T_VOICE, "", dur);
  if (saved && store::voice_write(*saved, g_rec, n)) store::save();
  pet::event(core::EV_VOICE_SENT, g_send_id, "", dur);
  pet::voice_sent();
  ui::toast("正在上传语音...", 2500);
}
}  // namespace

bool recording() { return g_rec_on; }
uint32_t rec_ms() { return g_rec_on ? millis() - g_rec_start : 0; }
bool sending() { return g_sending || !g_sync_q.empty() || !g_mb_clear.empty(); }

}  // namespace inbox
