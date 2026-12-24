// Companion app modules (device side of docs/07-companion-protocol.md).
//   store  - LittleFS persistence (inbox records, voice files, event ring, stats)
//   inbox  - messages: inbox/voice/receipt topics, WUF2 assembly, scheduled
//            show_at, playback, voice recording + quick replies (outgoing)
//   pet    - presence, free-mode behaviour, stats, events + log paging, cmd,
//            motion gestures, status JSON, clock
//   ui     - pages, buttons (§8.1), menus, notifications, dim/wake
// All functions are main-loop only unless noted.
#pragma once

#include <stdint.h>
#include <string>
#include "core.h"

namespace store {

enum : uint8_t { T_TEXT = 0, T_VOICE = 1 };
enum : uint8_t {
  F_OUT = 1,      // sent by the device
  F_READ = 2,     // incoming: opened/played. outgoing: phone read/played it
  F_PARTIAL = 4,  // voice had missing chunks (silence-filled)
  F_SHOWN = 8,    // became visible and the notification ran
  F_FILE = 16,    // voice PCM stored on LittleFS
};

struct Msg {
  char id[24];
  uint8_t type, flags;
  uint16_t sr;
  uint32_t ts, show_at, dur_ms, vbytes;
  char text[604];
};

constexpr int MAX_MSGS = 40;

void begin();
int count();
Msg& at(int i);                 // 0 = oldest
Msg* find(const char* id);
Msg* add(const Msg& m);         // evicts oldest when full
void remove(int i);
void save();                    // persist inbox records
// Voice PCM (int16 mono). Evicts oldest voices to stay under VOICE_BUDGET_BYTES.
bool voice_write(Msg& m, const int16_t* pcm, size_t n);
size_t voice_read(const Msg& m, size_t sample_off, int16_t* out, size_t n);
uint32_t voice_bytes_used();

void events_load(core::EventRing& r);
void event_put(const core::EventRing& r, uint32_t slot);

bool stats_load(core::Stats& s, uint32_t& saved_ts);
void stats_save(const core::Stats& s, uint32_t ts);

uint8_t volume_load();
void volume_save(uint8_t v);
uint8_t theme_load();
void theme_save(uint8_t t);

}  // namespace store

namespace inbox {

void begin();
void tick();
int unread();
// Visible messages (both directions), newest first.
int list(store::Msg** out, int max);
store::Msg* oldest_unread();
store::Msg* older_than(const store::Msg* m);
void open(store::Msg* m);                 // text: mark read (+receipt/event)
void toggle_play(store::Msg* m);          // voice play/stop
void stop_play();
bool is_playing(const store::Msg* m);
float play_progress();
void send_reply(const char* text);
bool rec_start();
void rec_finish();                        // <1 s cancels, else sends
bool recording();
uint32_t rec_ms();
bool sending();

}  // namespace inbox

namespace pet {

void begin();
void tick();
void event(uint8_t type, const char* s1 = "", const char* s2 = "", uint32_t num = 0);
const core::Stats& stats();
const core::Presence& presence();
bool asleep();                            // face-down sleep
bool xmas_skin();                         // global festive Christmas skin
void wake_up();                           // any key / flipped back
bool time_synced();
uint32_t now_ts();                        // Unix s, 0 if not synced
// interactions (§8.4)
void pat();
void feed(bool snack);
void play_ball();
void miss_you();
void msg_received();
void msg_consumed();                      // read text / played voice
void voice_sent();
void interacted();
std::string status_json();

}  // namespace pet

namespace ui {

void begin();
void tick();
void notify_new();                        // §8.2
void notify_low_battery(int pct);
void wake();                              // restore brightness
void toast(const char* text, uint32_t ms);
void draw_ota(int pct, const char* msg);
const char* page_name();
bool dimmed();
#ifdef NET_SERIAL_BRIDGE
void test_press(int btn, uint32_t ms, int n);   // btn 0=A 1=B 2=PWR(wake)
void screenshot();                              // publishes RGB565 canvas on "_shot"
#endif

}  // namespace ui

namespace ota {

void request(const char* url);
void tick();
bool active();

}  // namespace ota

namespace push {

void begin();
void notify(const char* title, const char* body);
bool configured();

}  // namespace push
