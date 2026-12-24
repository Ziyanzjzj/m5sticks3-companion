// LittleFS persistence. See app.h (namespace store).
//   /inbox.bin  magic + count + Msg[count]   (rewritten via tmp + rename)
//   /v/<id>     voice PCM int16 LE mono
//   /ev.bin     EventRing::N * 64 B slots, written in place per event
//   /stats.bin  magic + Stats + saved_ts
#include "app.h"
#include "config.h"

#include <Arduino.h>
#include <LittleFS.h>
#include <Preferences.h>
#include <string.h>
#include <vector>

namespace store {

namespace {
constexpr uint32_t INBOX_MAGIC = 0x31424E49;  // "INB1"
constexpr uint32_t STATS_MAGIC = 0x31545453;  // "STT1"
Msg* g_msgs = nullptr;
int g_n = 0;

String vpath(const Msg& m) { return String("/v/") + m.id; }
}  // namespace

void begin() {
  if (!LittleFS.begin(true)) Serial.println("[store] LittleFS mount failed");
  if (!LittleFS.exists("/v")) LittleFS.mkdir("/v");
  g_msgs = (Msg*)ps_calloc(MAX_MSGS, sizeof(Msg));
  File f = LittleFS.open("/inbox.bin", "r");
  if (f) {
    uint32_t magic = 0, n = 0;
    f.read((uint8_t*)&magic, 4);
    f.read((uint8_t*)&n, 4);
    if (magic == INBOX_MAGIC && n <= (uint32_t)MAX_MSGS &&
        f.read((uint8_t*)g_msgs, n * sizeof(Msg)) == n * sizeof(Msg)) {
      g_n = n;
    }
    f.close();
  }
  // delete voice files that no record references (e.g. power loss between
  // voice_write and save), so the budget matches what is really on flash
  File dir = LittleFS.open("/v");
  std::vector<String> orphans;
  for (File e = dir.openNextFile(); e; e = dir.openNextFile()) {
    String name = e.name();
    int slash = name.lastIndexOf('/');
    if (slash >= 0) name = name.substring(slash + 1);
    bool used = false;
    for (int i = 0; i < g_n && !used; i++) used = (g_msgs[i].flags & F_FILE) && name == g_msgs[i].id;
    if (!used) orphans.push_back(String("/v/") + name);
  }
  dir.close();
  for (auto& o : orphans) { Serial.printf("[store] orphan %s removed\n", o.c_str()); LittleFS.remove(o); }
  // drop records whose voice file vanished
  for (int i = g_n - 1; i >= 0; i--)
    if ((g_msgs[i].flags & F_FILE) && !LittleFS.exists(vpath(g_msgs[i]))) remove(i);
  Serial.printf("[store] %d msgs, voice %u B, fs %u/%u B\n", g_n, (unsigned)voice_bytes_used(),
                (unsigned)LittleFS.usedBytes(), (unsigned)LittleFS.totalBytes());
}

int count() { return g_n; }
Msg& at(int i) { return g_msgs[i]; }

Msg* find(const char* id) {
  for (int i = 0; i < g_n; i++) if (!strcmp(g_msgs[i].id, id)) return &g_msgs[i];
  return nullptr;
}

void remove(int i) {
  if (i < 0 || i >= g_n) return;
  if (g_msgs[i].flags & F_FILE) LittleFS.remove(vpath(g_msgs[i]));
  memmove(&g_msgs[i], &g_msgs[i + 1], (g_n - i - 1) * sizeof(Msg));
  g_n--;
}

Msg* add(const Msg& m) {
  if (g_n >= MAX_MSGS) {
    // prefer evicting the oldest already-read/acked message (keep un-acked F_OUT for phone backfill)
    int victim = 0;
    for (int i = 0; i < g_n; i++)
      if (g_msgs[i].flags & F_READ) { victim = i; break; }
    remove(victim);
  }
  g_msgs[g_n] = m;
  return &g_msgs[g_n++];
}

void save() {
  File f = LittleFS.open("/inbox.tmp", "w");
  if (!f) return;
  uint32_t hdr[2] = {INBOX_MAGIC, (uint32_t)g_n};
  size_t want = 8 + g_n * sizeof(Msg);
  size_t w = f.write((const uint8_t*)hdr, 8);
  w += f.write((const uint8_t*)g_msgs, g_n * sizeof(Msg));
  f.close();
  if (w != want) {   // FS full: keep the previous good file
    Serial.printf("[store] inbox save short write %u/%u\n", (unsigned)w, (unsigned)want);
    LittleFS.remove("/inbox.tmp");
    return;
  }
  LittleFS.rename("/inbox.tmp", "/inbox.bin");
}

uint32_t voice_bytes_used() {
  uint32_t t = 0;
  for (int i = 0; i < g_n; i++) if (g_msgs[i].flags & F_FILE) t += g_msgs[i].vbytes;
  return t;
}

bool voice_write(Msg& m, const int16_t* pcm, size_t n) {
  uint32_t need = n * 2;
  if (need > VOICE_BUDGET_BYTES) return false;
  while (voice_bytes_used() + need > VOICE_BUDGET_BYTES) {
    // prefer the oldest already-played/acked voice; keep un-acked outgoing voice for phone backfill
    int victim = -1;
    for (int pass = 0; pass < 2 && victim < 0; pass++)
      for (int i = 0; i < g_n; i++)
        if ((g_msgs[i].flags & F_FILE) && &g_msgs[i] != &m &&
            (pass || (g_msgs[i].flags & F_READ))) { victim = i; break; }
    if (victim < 0) break;
    Msg& v = g_msgs[victim];
    Serial.printf("[store] evict voice audio %s\n", v.id);
    LittleFS.remove(vpath(v));
    v.flags &= ~F_FILE;
    v.vbytes = 0;
    v.type = T_TEXT;                 // becomes an openable placeholder
    strcpy(v.text, "[语音已过期]");
  }
  File f = LittleFS.open(vpath(m), "w");
  if (!f) return false;
  size_t w = f.write((const uint8_t*)pcm, need);
  f.close();
  if (w != need) { LittleFS.remove(vpath(m)); return false; }
  m.flags |= F_FILE;
  m.vbytes = need;
  return true;
}

size_t voice_read(const Msg& m, size_t off, int16_t* out, size_t n) {
  File f = LittleFS.open(vpath(m), "r");
  if (!f) return 0;
  f.seek(off * 2);
  size_t r = f.read((uint8_t*)out, n * 2) / 2;
  f.close();
  return r;
}

void events_load(core::EventRing& r) {
  r.clear();
  bool ok = false;
  File f = LittleFS.open("/ev.bin", "r");
  if (f) {
    ok = f.size() == sizeof(r.slots) && f.read((uint8_t*)r.slots, sizeof(r.slots)) == sizeof(r.slots);
    f.close();
  }
  if (!ok) r.clear();
  r.rebuild();
  if (!ok) {
    File w = LittleFS.open("/ev.bin", "w");
    w.write((const uint8_t*)r.slots, sizeof(r.slots));
    w.close();
  }
}

void event_put(const core::EventRing& r, uint32_t slot) {
  File f = LittleFS.open("/ev.bin", "r+");
  if (!f) return;
  f.seek(slot * sizeof(core::Event));
  f.write((const uint8_t*)&r.at_slot(slot), sizeof(core::Event));
  f.close();
}

bool stats_load(core::Stats& s, uint32_t& ts) {
  File f = LittleFS.open("/stats.bin", "r");
  if (!f) return false;
  uint32_t magic = 0;
  core::Stats tmp;
  bool ok = f.read((uint8_t*)&magic, 4) == 4 && magic == STATS_MAGIC &&
            f.read((uint8_t*)&tmp, sizeof tmp) == sizeof tmp &&
            f.read((uint8_t*)&ts, 4) == 4;
  f.close();
  if (ok) { s = tmp; core::stats_clamp(s); }
  return ok;
}

void stats_save(const core::Stats& s, uint32_t ts) {
  File f = LittleFS.open("/stats.tmp", "w");
  if (!f) return;
  uint32_t magic = STATS_MAGIC;
  size_t w = f.write((const uint8_t*)&magic, 4);
  w += f.write((const uint8_t*)&s, sizeof s);
  w += f.write((const uint8_t*)&ts, 4);
  f.close();
  if (w != 8 + sizeof s) { LittleFS.remove("/stats.tmp"); return; }
  LittleFS.rename("/stats.tmp", "/stats.bin");
}

uint8_t volume_load() {
  Preferences p;
  p.begin("pet", true);
  uint8_t v = p.getUChar("vol", 150);
  p.end();
  return v;
}

void volume_save(uint8_t v) {
  Preferences p;
  p.begin("pet", false);
  p.putUChar("vol", v);
  p.end();
}

uint8_t theme_load() {
  Preferences p;
  p.begin("pet", true);
  uint8_t t = p.getUChar("theme", 1);  // default 1 = Christmas skin ON for Christmas Eve
  p.end();
  return t;
}

void theme_save(uint8_t t) {
  Preferences p;
  p.begin("pet", false);
  p.putUChar("theme", t);
  p.end();
}

}  // namespace store
