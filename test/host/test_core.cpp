// Assert-based host tests for src/core.cpp. Run: test/host/run.sh
#include "core.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>

using namespace core;

static int g_pass = 0;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); return false; } } while (0)
#define RUN(fn) do { bool ok = fn(); printf("%-28s %s\n", #fn, ok ? "PASS" : "FAIL"); if (!ok) fails++; else g_pass++; } while (0)

static bool test_msg_id() {
  std::string id = make_msg_id('d', 1789012345678ULL, 123456);
  CHECK(id[0] == 'd' && id[1] == '_');
  CHECK(id.size() <= 23);
  CHECK(valid_id(id.c_str()));
  // base36 round-trip of the time part
  size_t a = 2, b = id.find('_', 2);
  CHECK(std::stoull(id.substr(a, b - a), nullptr, 36) == 1789012345678ULL);
  CHECK(id.size() - b - 1 == 4);
  CHECK(make_msg_id('d', 1, 0) != make_msg_id('d', 1, 1));
  CHECK(!valid_id(""));
  CHECK(!valid_id("a\"b"));
  CHECK(!valid_id("abcdefghijklmnopqrstuvwx"));  // 24 chars
  CHECK(valid_id("p_lq2x9a1b_k3f9"));
  return true;
}

static bool test_show_at() {
  CHECK(msg_visible(0, 0, false));
  CHECK(!msg_visible(1000, 5000, false));   // unsynced -> hold
  CHECK(!msg_visible(6000, 5000, true));
  CHECK(msg_visible(5000, 5000, true));
  return true;
}

static std::vector<uint8_t> frame(const char* id, uint16_t seq, uint16_t total, size_t n, int16_t val) {
  std::vector<int16_t> pcm(n, val);
  std::vector<uint8_t> b(WUF2_HDR + n * 2);
  size_t len = wuf2_build(b.data(), b.size(), 8000, seq, total, id, pcm.data(), n);
  b.resize(len);
  return b;
}

static bool test_wuf2_parse() {
  auto f = frame("p_abc_1234", 3, 10, 1024, -2);
  CHECK(f.size() == 36 + 2048);
  Wuf2 w;
  CHECK(wuf2_parse(f.data(), f.size(), w));
  CHECK(w.sr == 8000 && w.ch == 1 && w.bits == 16 && w.seq == 3 && w.total == 10);
  CHECK(!strcmp(w.id, "p_abc_1234") && w.n == 1024);
  CHECK((int16_t)(w.pcm[0] | (w.pcm[1] << 8)) == -2);
  // bad magic / seq >= total / too many samples / short header
  auto bad = f; bad[3] = 'F';
  CHECK(!wuf2_parse(bad.data(), bad.size(), w));
  auto f2 = frame("x", 10, 10, 4, 0);
  CHECK(!wuf2_parse(f2.data(), f2.size(), w));
  auto big = frame("x", 0, 1, 1025, 0);
  CHECK(!wuf2_parse(big.data(), big.size(), w));
  CHECK(!wuf2_parse(f.data(), 20, w));
  // header only (0 samples) is legal
  auto f3 = frame("x", 0, 1, 0, 0);
  CHECK(wuf2_parse(f3.data(), f3.size(), w) && w.n == 0);
  return true;
}

static bool feed(VoiceAsm& a, const std::vector<uint8_t>& f, uint32_t now) {
  Wuf2 w;
  if (!wuf2_parse(f.data(), f.size(), w)) return false;
  a.chunk(w, now);
  return true;
}

static bool test_asm_out_of_order() {
  VoiceAssembler va;
  // chunks before meta, reversed, plus a duplicate
  for (int s = 4; s >= 0; s--) {
    auto f = frame("p_v1", s, 5, s == 4 ? 100 : 1024, (int16_t)(s + 1));
    CHECK(feed(va.get("p_v1", 100), f, 100));
  }
  CHECK(feed(va.get("p_v1", 101), frame("p_v1", 2, 5, 1024, 99), 101));  // dup ignored
  CHECK(va.ready(102, 10000) == -1);             // no meta yet, not timed out
  va.get("p_v1", 103).meta(528, 8000, 5, 1, 0, 103);
  int i = va.ready(104, 10000);
  CHECK(i == 0);
  bool partial = true;
  size_t n = va.slots[i].finish(partial);
  const int16_t* pcm = va.slots[i].buf.get();
  CHECK(!partial);
  CHECK(n == 4 * 1024 + 100);
  CHECK(pcm[0] == 1 && pcm[1024] == 2 && pcm[2048] == 3 && pcm[4096] == 5);
  va.drop(i);
  CHECK(va.slots.empty());
  return true;
}

static bool test_asm_partial_timeout() {
  VoiceAssembler va;
  va.get("p_v2", 0).meta(640, 8000, 5, 1, 0, 0);
  CHECK(feed(va.get("p_v2", 10), frame("p_v2", 0, 5, 1024, 7), 10));
  CHECK(feed(va.get("p_v2", 20), frame("p_v2", 3, 5, 1024, 8), 20));
  CHECK(va.ready(9000, 10000) == -1);
  CHECK(va.ready(10020, 10000) == 0);            // 10 s after last chunk
  bool partial = false;
  size_t n = va.slots[0].finish(partial);
  const int16_t* pcm = va.slots[0].buf.get();
  CHECK(partial);
  CHECK(n == 5 * 1024);                          // gaps silence-filled
  CHECK(pcm[0] == 7 && pcm[1024] == 0 && pcm[3 * 1024] == 8 && pcm[4 * 1024] == 0);
  // meta-only assembly times out to all-silence partial
  VoiceAssembler vb;
  vb.get("p_v3", 0).meta(300, 8000, 3, 1, 0, 0);
  CHECK(vb.ready(10000, 10000) == 0);
  CHECK(vb.slots[0].finish(partial) == 3 * 1024 && partial);
  // chunks complete but meta missing: completes only on timeout
  VoiceAssembler vc;
  CHECK(feed(vc.get("p_v4", 0), frame("p_v4", 0, 1, 50, 1), 0));
  CHECK(vc.ready(5000, 10000) == -1);
  CHECK(vc.ready(10000, 10000) == 0);
  CHECK(!vc.slots[0].has_meta);
  CHECK(vc.slots[0].finish(partial) == 50 && !partial);
  return true;
}

static bool test_asm_small_chunks_and_limits() {
  // sender using 512-sample chunks: compaction must be gap-free
  VoiceAssembler va;
  for (int s = 0; s < 4; s++) CHECK(feed(va.get("p_s", 0), frame("p_s", 3 - s, 4, 512, (int16_t)(10 + 3 - s)), 0));
  va.get("p_s", 0).meta(256, 8000, 4, 1, 0, 0);
  bool partial;
  size_t n = va.slots[0].finish(partial);
  const int16_t* p = va.slots[0].buf.get();
  CHECK(!partial && n == 2048 && p[0] == 10 && p[511] == 10 && p[512] == 11 && p[1536] == 13 && p[2047] == 13);
  // missing middle 512-chunk -> 512 zeros, not 1024
  VoiceAssembler vb;
  for (int s : {0, 2}) CHECK(feed(vb.get("p_t", 0), frame("p_t", s, 3, 512, 5), 0));
  n = vb.slots[0].finish(partial);
  CHECK(partial && n == 1536 && vb.slots[0].buf[512] == 0 && vb.slots[0].buf[1024] == 5);
  // invalid sample rates are rejected (sr=0 used to reach a division)
  std::vector<int16_t> pcm(16, 1);
  std::vector<uint8_t> b(36 + 32);
  Wuf2 w;
  for (uint16_t sr : {0, 1, 44100, 22050}) {
    wuf2_build(b.data(), b.size(), sr, 0, 1, "p_x", pcm.data(), 16);
    CHECK(!wuf2_parse(b.data(), b.size(), w));
  }
  wuf2_build(b.data(), b.size(), 16000, 0, 1, "p_x", pcm.data(), 16);
  CHECK(wuf2_parse(b.data(), b.size(), w) && w.sr == 16000);
  // meta with bogus sr keeps the 8 kHz default; absurd chunk count rejected
  VoiceAsm a;
  a.meta(1000, 0, 5, 1, 0, 0);
  CHECK(a.sr == 8000 && a.total == 5);
  VoiceAsm big;
  big.meta(1000, 8000, VOICE_MAX_CHUNKS + 1, 1, 0, 0);
  CHECK(big.total == 0 && !big.buf);
  return true;
}

static bool test_millis_wrap() {
  // assembly timeout across the 32-bit millis wrap
  VoiceAssembler va;
  uint32_t t = 0xFFFFF000u;
  va.get("p_w", t).meta(100, 8000, 2, 1, 0, t);
  CHECK(va.ready(t + 5000, 10000) == -1);        // wrapped, 5 s later
  CHECK(va.ready(t + 10000, 10000) == 0);
  // poke cooldown across the wrap, and with a large uptime (> 2^31 ms)
  for (uint32_t base : {0xFFFFFF00u, 0x90000000u}) {
    MotionFsm m(1.4f, 2.2f, 300, 2000);
    int pokes = 0;
    uint32_t now = base;
    for (int rep = 0; rep < 2; rep++) {
      for (int k = 0; k < 20; k++, now += 5) m.update(now, 1.8f);
      for (int k = 0; k < 60; k++, now += 5) pokes += m.update(now, 1.0f) == M_POKE;
    }
    CHECK(pokes == 1);                            // second tap inside 2 s cooldown
    now += 2500;
    for (int k = 0; k < 20; k++, now += 5) m.update(now, 1.8f);
    for (int k = 0; k < 60; k++, now += 5) pokes += m.update(now, 1.0f) == M_POKE;
    CHECK(pokes == 2);
  }
  // button hold/double across the wrap
  BtnFsm b;
  uint32_t s = 0xFFFFFF80u;
  b.update(true, s, true, 600, 300);
  CHECK(b.update(true, s + 600, true, 600, 300) == B_HOLD);
  return true;
}

static bool test_asm_eviction() {
  VoiceAssembler va;
  for (int i = 0; i < 5; i++) {
    char id[8]; snprintf(id, sizeof id, "p_%d", i);
    va.get(id, i * 10);
  }
  CHECK(va.slots.size() == VoiceAssembler::MAX);
  CHECK(va.slots[0].id == "p_2");
  return true;
}

static EventRing g_ring;
static bool test_event_ring() {
  EventRing& r = g_ring;
  r.clear();
  Event out[20];
  uint32_t upto; bool more;
  CHECK(r.page(0, out, 20, upto, more) == 0 && !more && upto == 0);
  for (int i = 0; i < 45; i++) r.add(EV_PAT, 1000 + i);
  CHECK(r.last_seq == 45);
  int n = r.page(0, out, 20, upto, more);
  CHECK(n == 20 && more && upto == 20 && out[0].seq == 1 && out[19].seq == 20);
  n = r.page(upto, out, 20, upto, more);
  CHECK(n == 20 && more && upto == 40 && out[0].seq == 21);
  n = r.page(upto, out, 20, upto, more);
  CHECK(n == 5 && !more && upto == 45 && out[4].seq == 45);
  n = r.page(45, out, 20, upto, more);
  CHECK(n == 0 && !more && upto == 45);
  // exactly 20 remaining -> more must be false
  n = r.page(25, out, 20, upto, more);
  CHECK(n == 20 && !more && upto == 45);
  // wrap: window keeps last N
  for (int i = 0; i < 600; i++) r.add(EV_POKE, 2000 + i);
  CHECK(r.last_seq == 645);
  n = r.page(0, out, 20, upto, more);
  CHECK(n == 20 && out[0].seq == 645 - EventRing::N + 1 && more);
  for (int k = 1; k < n; k++) CHECK(out[k].seq == out[k - 1].seq + 1);
  // persistence: rebuild from raw slots restores seq
  static EventRing r2;
  memcpy(r2.slots, r.slots, sizeof r.slots);
  r2.rebuild();
  CHECK(r2.last_seq == 645);
  CHECK(r2.slots[r2.add(EV_WAKE, 1) ].seq == 646);
  // corrupted slot is dropped and skipped by paging
  r2.slots[10].seq = 3;   // doesn't map to slot 10
  r2.rebuild();
  CHECK(r2.slots[10].seq == 0);
  n = r2.page(0, out, 20, upto, more);
  for (int k = 0; k < n; k++) CHECK(out[k].seq % EventRing::N != 10);
  return true;
}

static bool test_event_json() {
  Event e{};
  e.seq = 7; e.ts = 1789012345; e.type = EV_REPLY_SENT;
  strcpy(e.s1, "d_abc_1234"); strcpy(e.s2, "收到啦");
  char buf[256];
  CHECK(event_json(e, buf, sizeof buf));
  CHECK(!strcmp(buf, "{\"seq\":7,\"ts\":1789012345,\"type\":\"reply_sent\",\"data\":{\"id\":\"d_abc_1234\",\"text\":\"收到啦\"}}"));
  e.type = EV_PLAYED; e.num = 8200;
  event_json(e, buf, sizeof buf);
  CHECK(strstr(buf, "\"type\":\"played\",\"data\":{\"id\":\"d_abc_1234\",\"dur_ms\":8200}"));
  e.type = EV_PAT;
  event_json(e, buf, sizeof buf);
  CHECK(strstr(buf, "\"data\":{}}"));
  e.type = EV_FEED; strcpy(e.s1, "rice");
  event_json(e, buf, sizeof buf);
  CHECK(strstr(buf, "\"feed\",\"data\":{\"item\":\"rice\"}"));
  e.type = EV_LOW_BATTERY; e.num = 12;
  event_json(e, buf, sizeof buf);
  CHECK(strstr(buf, "\"type\":\"low_battery\",\"data\":{\"battery\":12}"));
  CHECK(!strcmp(ev_name(EV_MISS_YOU), "miss_you") && !strcmp(ev_name(EV_WAKE), "wake") &&
        !strcmp(ev_name(EV_LOW_BATTERY), "low_battery"));
  CHECK(event_json(e, buf, 10) == 0);   // too small
  return true;
}

static bool near(float a, float b) { return fabsf(a - b) < 0.05f; }

static bool test_stats() {
  Stats s; s.food = 50; s.mood = 50; s.energy = 50; s.love = 50; s.idle_s = 0;
  stats_decay(s, 3600, false);
  CHECK(near(s.food, 42) && near(s.mood, 46) && near(s.energy, 45) && near(s.love, 50));
  stats_decay(s, 3600, true);
  CHECK(near(s.energy, 65));
  // hunger: food<20 doubles mood loss
  Stats h; h.food = 15; h.mood = 60;
  stats_decay(h, 3600, false);
  CHECK(near(h.mood, 52));
  // clamps
  Stats c; c.food = 6;
  stats_decay(c, 10 * 3600, false);
  CHECK(c.food == STAT_MIN && c.mood >= STAT_MIN);
  stats_add(c, 500, 0, 0, 0);
  CHECK(c.food == STAT_MAX);
  // love: nothing for the first 24 h idle, then -2/h
  Stats l; l.love = 90; l.idle_s = 0;
  stats_decay(l, 24 * 3600, false);
  CHECK(near(l.love, 90));
  stats_decay(l, 3 * 3600, false);
  CHECK(near(l.love, 84));
  Stats l2; l2.love = 90; l2.idle_s = 23 * 3600;
  stats_decay(l2, 2 * 3600, false);   // only 1 h is beyond 24 h
  CHECK(near(l2.love, 88));
  // catch-up clamp
  CHECK(catchup_seconds(100000, 100, 0) == 0);              // never saved
  CHECK(catchup_seconds(100000, 100, 90000) == 9900);
  CHECK(catchup_seconds(100000, 100, 99950) == 0);           // saved after boot
  CHECK(catchup_seconds(1000000, 10, 1) == 48 * 3600);
  // catch-up of 48h on full stats ends at floor but never below 5
  Stats f;
  stats_decay(f, catchup_seconds(1000000, 10, 1), false);
  CHECK(f.food == STAT_MIN && f.mood == STAT_MIN && f.energy == STAT_MIN);
  CHECK(f.love < 80 && f.love >= STAT_MIN);
  return true;
}

static bool test_presence() {
  Presence p;
  presence_set(p, "sync", "eat", "", 100, 200);
  CHECK(p.sync && !strcmp(p.act, "eat") && !strcmp(p.label, "我在吃饭"));
  CHECK(act_anim(p.act) == A_EAT);
  CHECK(!presence_expired(p, 199, true));
  CHECK(presence_expired(p, 200, true));
  CHECK(!presence_expired(p, 500, false));   // unsynced: keep
  presence_set(p, "sync", "work", "", 100, 0);
  CHECK(!presence_expired(p, 99999999, true));   // until=0 manual
  CHECK(act_anim("work") == A_WORK && act_anim("code") == A_CODING &&
        act_anim("music") == A_HEADPHONE && act_anim("drive") == A_DRIVE);
  CHECK(act_anim("game") == A_GAME && act_anim("tired") == A_TIRED &&
        act_anim("movie") == A_MOVIE && act_anim("workout") == A_WORKOUT &&
        act_anim("drink") == A_DRINK && act_anim("hug") == A_HUG &&
        act_anim("hungry") == A_HUNGRY && act_anim("xmas") == A_XMAS);
  presence_set(p, "sync", "dance", "", 1, 0);    // unknown -> idle
  CHECK(!strcmp(p.act, "idle") && act_anim(p.act) == A_IDLE && !strcmp(p.label, "在发呆"));
  presence_set(p, "sync", "sleep", "晚安呀", 1, 0);
  CHECK(!strcmp(p.label, "晚安呀") && act_anim(p.act) == A_SLEEP);
  presence_set(p, "free", nullptr, nullptr, 5, 0);
  CHECK(!p.sync && p.since == 5 && !presence_expired(p, 1u << 31, true));
  // long label truncated on a UTF-8 boundary
  std::string lng; for (int i = 0; i < 40; i++) lng += "字";
  presence_set(p, "sync", "eat", lng.c_str(), 1, 0);
  CHECK(strlen(p.label) % 3 == 0 && strlen(p.label) < sizeof p.label);
  return true;
}

static bool test_buttons() {
  BtnFsm b;
  // single click without double detection fires on release
  CHECK(b.update(true, 0, false, 600, 300) == B_NONE);
  CHECK(b.update(false, 80, false, 600, 300) == B_CLICK);
  // with double detection: click decided after window
  BtnFsm d;
  d.update(true, 0, true, 600, 300);
  CHECK(d.update(false, 80, true, 600, 300) == B_NONE);
  CHECK(d.update(false, 200, true, 600, 300) == B_NONE);
  CHECK(d.update(false, 380, true, 600, 300) == B_CLICK);
  // double click
  d.update(true, 1000, true, 600, 300);
  d.update(false, 1060, true, 600, 300);
  d.update(true, 1150, true, 600, 300);
  CHECK(d.update(false, 1220, true, 600, 300) == B_DOUBLE);
  CHECK(d.update(false, 2000, true, 600, 300) == B_NONE);
  // hold
  BtnFsm h;
  h.update(true, 0, true, 600, 300);
  CHECK(h.update(true, 599, true, 600, 300) == B_NONE);
  CHECK(h.update(true, 600, true, 600, 300) == B_HOLD);
  CHECK(h.update(true, 900, true, 600, 300) == B_NONE);
  CHECK(h.update(false, 1500, true, 600, 300) == B_HOLD_END);
  CHECK(h.update(false, 2500, true, 600, 300) == B_NONE);
  return true;
}

static bool test_motion() {
  MotionFsm m(1.4f, 2.2f, 300, 2000);
  uint32_t t = 0;
  // rest
  for (; t < 100; t += 5) CHECK(m.update(t, 1.0f) == M_NONE);
  // short tap 1.8 g for 100 ms -> poke when it settles
  int pokes = 0, diz = 0;
  for (; t < 200; t += 5) m.update(t, 1.8f);
  for (; t < 500; t += 5) { auto e = m.update(t, 1.0f); pokes += e == M_POKE; }
  CHECK(pokes == 1);
  // second tap within cooldown -> ignored
  for (; t < 600; t += 5) m.update(t, 1.8f);
  for (; t < 900; t += 5) { auto e = m.update(t, 1.0f); pokes += e == M_POKE; }
  CHECK(pokes == 1);
  t = 5000;
  // violent shake: oscillating 3 g / 1.6 g for 600 ms -> one dizzy, no poke
  for (uint32_t s = t; t < s + 600; t += 5) { auto e = m.update(t, ((t / 20) & 1) ? 3.0f : 1.6f); diz += e == M_DIZZY; pokes += e == M_POKE; }
  for (; t < 6000; t += 5) { auto e = m.update(t, 1.0f); diz += e == M_DIZZY; pokes += e == M_POKE; }
  CHECK(diz == 1 && pokes == 1);
  // gentle long sway (1.6 g, 800 ms) -> nothing
  t = 20000;
  for (uint32_t s = t; t < s + 800; t += 5) { auto e = m.update(t, 1.6f); diz += e == M_DIZZY; pokes += e == M_POKE; }
  for (; t < 21500; t += 5) { auto e = m.update(t, 1.0f); diz += e == M_DIZZY; pokes += e == M_POKE; }
  CHECK(diz == 1 && pokes == 1);
  return true;
}

static bool test_low_batt() {
  LowBattFsm lb(15, 20, 900000);
  // normal / charging / single glitch -> none
  CHECK(lb.update(1000, 50, false) == LB_NONE);
  CHECK(lb.update(2000, 14, true) == LB_NONE);
  CHECK(lb.update(3000, 14, false) == LB_NONE);   // 1st low sample
  CHECK(lb.update(4000, 18, false) == LB_NONE);   // recovered before 2nd sample
  CHECK(lb.update(5000, 14, false) == LB_NONE);   // 1st low sample again
  CHECK(lb.update(6000, 13, false) == LB_ENTER);  // 2nd consecutive -> enter
  // no immediate repeat; reminds after 15 min
  CHECK(lb.update(100000, 12, false) == LB_NONE);
  CHECK(lb.update(905999, 12, false) == LB_NONE);
  CHECK(lb.update(906000, 12, false) == LB_REMIND);
  // hysteresis: 18% stays active, >= 20% or charging clears
  CHECK(lb.update(910000, 18, false) == LB_NONE && lb.active);
  CHECK(lb.update(920000, 20, false) == LB_NONE && !lb.active);
  // re-entering works after clear, charging clears immediately
  CHECK(lb.update(930000, 10, false) == LB_NONE);
  CHECK(lb.update(931000, 10, false) == LB_ENTER);
  CHECK(lb.update(932000, 10, true) == LB_NONE && !lb.active);
  return true;
}

static bool test_portal_and_ota_helpers() {
  CHECK(is_placeholder_cred(nullptr));
  CHECK(is_placeholder_cred(""));
  CHECK(is_placeholder_cred("your-ssid"));
  CHECK(is_placeholder_cred("xxxxxxxx.s1.eu.hivemq.cloud"));
  CHECK(!is_placeholder_cred("MyHomeWiFi"));
  CHECK(!is_placeholder_cred("abc123.s1.eu.hivemq.cloud"));

  CHECK(valid_ota_url("https://example.com/fw.bin"));
  CHECK(valid_ota_url("http://192.168.1.5:8080/firmware.bin"));
  CHECK(!valid_ota_url(nullptr));
  CHECK(!valid_ota_url("ftp://example.com/fw.bin"));
  CHECK(!valid_ota_url("https://"));
  CHECK(!valid_ota_url("https:///fw.bin"));
  CHECK(!valid_ota_url("https://example.com/fw bin"));
  std::string too_long = "https://example.com/" + std::string(260, 'a');
  CHECK(!valid_ota_url(too_long.c_str()));

  CHECK(html_escape("<script>\"a\"&'b'</script>") ==
        "&lt;script&gt;&quot;a&quot;&amp;&#39;b&#39;&lt;/script&gt;");
  CHECK(html_escape("normal-WiFi_5G") == "normal-WiFi_5G");

  // push config parser: PushPlus token, ServerChan SendKey, webhook/Bark URL, invalid
  CHECK(parse_push_config(nullptr).kind == PUSH_NONE);
  CHECK(parse_push_config("").kind == PUSH_NONE);
  CHECK(parse_push_config("your-push-token").kind == PUSH_NONE);
  CHECK(parse_push_config("short").kind == PUSH_NONE);
  auto pp = parse_push_config("a1b2c3d4e5f6g7h8");
  CHECK(pp.kind == PUSH_PUSHPLUS && pp.token == "a1b2c3d4e5f6g7h8" &&
        pp.endpoint == "https://www.pushplus.plus/send");
  auto sc = parse_push_config("SCT123456Tabcdef");
  CHECK(sc.kind == PUSH_SERVERCHAN &&
        sc.endpoint == "https://sctapi.ftqq.com/SCT123456Tabcdef.send");
  auto sc_url = parse_push_config("https://sctapi.ftqq.com/SCT999.send");
  CHECK(sc_url.kind == PUSH_SERVERCHAN && sc_url.endpoint == "https://sctapi.ftqq.com/SCT999.send");
  auto wh = parse_push_config("https://api.day.app/MyBarkKey123");
  CHECK(wh.kind == PUSH_WEBHOOK && wh.endpoint == "https://api.day.app/MyBarkKey123");
  CHECK(parse_push_config("bad token with space").kind == PUSH_NONE);

  // wildcard topic matcher
  CHECK(topic_match("inbox/to-pet", "inbox/to-pet"));
  CHECK(!topic_match("inbox/to-pet", "inbox/to-pet/1"));
  CHECK(topic_match("mb/to/#", "mb/to/p_abc_1234"));
  CHECK(topic_match("mb/to/#", "mb/to/p_abc_1234/0"));
  CHECK(!topic_match("mb/to/#", "mb/from/d_abc_1234"));
  CHECK(!topic_match("mb/to/#", "mb/to"));
  return true;
}

int main() {
  int fails = 0;
  RUN(test_msg_id);
  RUN(test_show_at);
  RUN(test_wuf2_parse);
  RUN(test_asm_out_of_order);
  RUN(test_asm_partial_timeout);
  RUN(test_asm_small_chunks_and_limits);
  RUN(test_millis_wrap);
  RUN(test_asm_eviction);
  RUN(test_event_ring);
  RUN(test_event_json);
  RUN(test_stats);
  RUN(test_presence);
  RUN(test_buttons);
  RUN(test_motion);
  RUN(test_low_batt);
  RUN(test_portal_and_ota_helpers);
  printf("\n%d passed, %d failed\n", g_pass, fails);
  return fails ? 1 : 0;
}
