// Firmware entry point for the M5StickS3 electronic pet dog.
//
// Wires together: net (WiFi + MQTT) <-> buddy (character + UI) <-> audio.
// Each subsystem owns its hardware; this file is just the "glue" that maps
// incoming MQTT topics to higher-level actions.
//
// MQTT contract: see docs/04-remote-comm.md and docs/06-pet-dog-design.md.
#include <M5Unified.h>
#include <ArduinoJson.h>
#include <string.h>

#include "audio.h"
#include "buddy.h"
#include "config.h"
#include "net.h"
#include "secrets.h"

// ---- helpers (application-layer glue) ----

// Map a cmd string -> buddy::State. Returns STATE_COUNT for unknown cmds.
static buddy::State stateForCmd(const char* cmd) {
  if (!cmd) return buddy::STATE_COUNT;
  if (strcmp(cmd, "celebrate") == 0) return buddy::CELEBRATE;
  if (strcmp(cmd, "heart")     == 0) return buddy::HEART;
  if (strcmp(cmd, "happy")     == 0) return buddy::CELEBRATE;
  if (strcmp(cmd, "love")      == 0) return buddy::HEART;
  if (strcmp(cmd, "sleep")     == 0) return buddy::SLEEP;
  if (strcmp(cmd, "play")      == 0) return buddy::ATTENTION;
  if (strcmp(cmd, "pat")       == 0) return buddy::ATTENTION;
  if (strcmp(cmd, "feed")      == 0) return buddy::ATTENTION;
  if (strcmp(cmd, "dizzy")     == 0) return buddy::DIZZY;
  return buddy::STATE_COUNT;
}

// Handler: pet/<PET_ID>/cmd  --  JSON like {"cmd":"celebrate","ttl":5}
// or {"cmd":"say","text":"想你了"}.
static void handleCmd(const uint8_t* payload, size_t len) {
  StaticJsonDocument<256> doc;
  DeserializationError err = deserializeJson(doc, payload, len);
  if (err) return;

  const char* cmd = doc["cmd"] | (const char*)nullptr;
  if (!cmd) return;

  // "say"/"speak" -> overlay text on display
  if (strcmp(cmd, "say") == 0 || strcmp(cmd, "speak") == 0) {
    const char* text = doc["text"] | (const char*)nullptr;
    if (text) {
      uint32_t ttl = (uint32_t)(doc["ttl_ms"] | 4000);
      buddy::show_message(text, ttl);
    }
    return;
  }

  // Everything else -> state change
  buddy::State s = stateForCmd(cmd);
  if (s == buddy::STATE_COUNT) return;
  uint32_t ttl_ms = 0;
  if (doc.containsKey("ttl_ms"))   ttl_ms = (uint32_t)doc["ttl_ms"];
  else if (doc.containsKey("ttl")) ttl_ms = (uint32_t)doc["ttl"] * 1000UL;
  buddy::set_state(s, ttl_ms);
}

// Handler: pet/<PET_ID>/msg/to-pet  --  raw UTF-8 text to display.
static void handleMsg(const uint8_t* payload, size_t len) {
  // Copy into a NUL-terminated stack buffer (small messages only).
  char buf[256];
  size_t n = len < sizeof(buf) - 1 ? len : sizeof(buf) - 1;
  memcpy(buf, payload, n);
  buf[n] = '\0';
  buddy::show_message(buf, 5000);
  buddy::set_state(buddy::ATTENTION, 5000);
}

// Handler: pet/<PET_ID>/audio/to-pet  --  WUFF-framed PCM chunk.
// header (8B): 'W' 'U' 'F' 'F' | sample_rate (u16 LE) | channels (u8) | bits (u8)
static void handleAudio(const uint8_t* payload, size_t len) {
  if (len <= AUDIO_CHUNK_HEADER_BYTES) return;
  if (payload[0] != AUDIO_CHUNK_MAGIC0 || payload[1] != AUDIO_CHUNK_MAGIC1 ||
      payload[2] != AUDIO_CHUNK_MAGIC2 || payload[3] != AUDIO_CHUNK_MAGIC3) {
    return;
  }
  uint16_t sample_rate = (uint16_t)payload[4] | ((uint16_t)payload[5] << 8);
  // payload[6] = channels (ignored for now; we play mono)
  // payload[7] = bits     (assume 16)

  const int16_t* pcm =
      reinterpret_cast<const int16_t*>(payload + AUDIO_CHUNK_HEADER_BYTES);
  size_t n_samples = (len - AUDIO_CHUNK_HEADER_BYTES) / sizeof(int16_t);
  audio::enqueue_play(pcm, n_samples, sample_rate);
}

// Callback: audio module fires this for every captured chunk while in
// MODE_RECORDING. We prepend the WUFF header and publish to MQTT so the
// PWA can hear the dog. Runs on the audio task; keep it short.
static constexpr uint16_t kRecordSampleRate = 16000;
static void onRecordedChunk(const int16_t* pcm, size_t n_samples) {
  static uint8_t buf[2 + 2048 + AUDIO_CHUNK_HEADER_BYTES];  // 1024 samples * 2 + headroom
  size_t pcm_bytes = n_samples * sizeof(int16_t);
  if (pcm_bytes + AUDIO_CHUNK_HEADER_BYTES > sizeof(buf)) return;

  buf[0] = AUDIO_CHUNK_MAGIC0;
  buf[1] = AUDIO_CHUNK_MAGIC1;
  buf[2] = AUDIO_CHUNK_MAGIC2;
  buf[3] = AUDIO_CHUNK_MAGIC3;
  buf[4] = kRecordSampleRate & 0xFF;
  buf[5] = (kRecordSampleRate >> 8) & 0xFF;
  buf[6] = 1;     // channels (mono)
  buf[7] = 16;    // bits per sample
  memcpy(buf + AUDIO_CHUNK_HEADER_BYTES, pcm, pcm_bytes);
  net::publish(TOPIC_SUFFIX_AUDIO_FROM, buf, AUDIO_CHUNK_HEADER_BYTES + pcm_bytes);
}

// Push the current buddy state to MQTT whenever it changes.
// (Buddy itself is UI-only; we observe it from the glue layer.)
static void publishStateIfChanged() {
  static buddy::State last_published = buddy::STATE_COUNT;
  buddy::State s = buddy::current_state();
  if (s == last_published) return;
  last_published = s;

  static const char* const NAMES[] = {
    "sleep", "idle", "busy", "attention", "celebrate", "dizzy", "heart"
  };
  if (s >= buddy::STATE_COUNT) return;
  char json[64];
  snprintf(json, sizeof(json), "{\"state\":\"%s\"}", NAMES[s]);
  net::publish_json(TOPIC_SUFFIX_STATE, json);
}

// Push-to-talk: holding button B starts a record stream; releasing stops.
// The chunk callback above fires while held; the phone PWA hears it.
static void handlePushToTalk() {
  if (M5.BtnB.wasPressed()) {
    audio::start_record_stream(kRecordSampleRate);
    buddy::set_state(buddy::BUSY, 0);
  } else if (M5.BtnB.wasReleased()) {
    audio::stop_record_stream();
    buddy::set_state(buddy::IDLE, 0);
  }
}

// ---- Arduino entry points ----

void setup() {
  auto cfg = M5.config();
  M5.begin(cfg);
  M5.Display.setRotation(0);             // portrait, USB-C / button A at bottom
  M5.Display.fillScreen(0x0000);          // wipe any previous-firmware framebuffer

  net::begin();
  buddy::begin();
  audio::begin();

  net::on(TOPIC_SUFFIX_CMD,      handleCmd);
  net::on(TOPIC_SUFFIX_MSG_TO,   handleMsg);
  net::on(TOPIC_SUFFIX_AUDIO_TO, handleAudio);

  audio::on_record_chunk(onRecordedChunk);
}

void loop() {
  M5.update();
  net::tick();
  audio::tick();
  buddy::tick();
  handlePushToTalk();
  publishStateIfChanged();
  delay(2);
}
