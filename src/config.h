// Project-wide compile-time configuration.
// Topic templates, intervals, buffer sizes. Anything credential-y lives in secrets.h.
#pragma once

// ---------- MQTT topic layout (see docs/04-remote-comm.md) ----------
// Full topic = "pet/" PET_ID "/" <suffix>
// PET_ID comes from secrets.h so users can pick their own pet name.
#define TOPIC_BASE_PREFIX        "pet/"

// Subscribed (phone -> pet)
#define TOPIC_SUFFIX_CMD         "cmd"
#define TOPIC_SUFFIX_MSG_TO      "msg/to-pet"
#define TOPIC_SUFFIX_AUDIO_TO    "audio/to-pet"

// Published (pet -> phone)
#define TOPIC_SUFFIX_STATE       "state"
#define TOPIC_SUFFIX_STATUS      "status"
#define TOPIC_SUFFIX_MSG_FROM    "msg/from-pet"
#define TOPIC_SUFFIX_AUDIO_FROM  "audio/from-pet"

// ---------- Intervals ----------
// Doubles as a heartbeat: the PWA marks the device offline if no `status`
// arrives within 30 s, so we keep this comfortably below that window.
#define NET_STATUS_PUBLISH_INTERVAL_MS    7000UL   // status JSON every 7 s
#define NET_WIFI_RECONNECT_MIN_MS         1000UL
#define NET_WIFI_RECONNECT_MAX_MS        60000UL   // exponential backoff cap
#define NET_MQTT_RECONNECT_MIN_MS         1000UL
#define NET_MQTT_RECONNECT_MAX_MS        30000UL

// ---------- Buffers ----------
// PubSubClient buffer must hold the largest audio chunk we ever send/recv.
// docs/06-pet-dog-design.md uses 1024 samples * 2 bytes + 8B header = 2056 B,
// but allow headroom for retain backlog & overhead.
#define NET_MQTT_BUFFER_SIZE             4096

// ---------- Audio chunk header ('WUFF') ----------
// Used by audio/to-pet and audio/from-pet payloads.
// header (8 bytes): magic 'W','U','F','F' | sample_rate (u16 LE) | channels (u8) | bits (u8)
#define AUDIO_CHUNK_MAGIC0  'W'
#define AUDIO_CHUNK_MAGIC1  'U'
#define AUDIO_CHUNK_MAGIC2  'F'
#define AUDIO_CHUNK_MAGIC3  'F'
#define AUDIO_CHUNK_HEADER_BYTES 8
