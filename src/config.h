// Project-wide compile-time configuration.
// Topic suffixes, intervals, buffer sizes, tuning knobs. Credentials live in secrets.h.
// Contract: docs/07-companion-protocol.md
#pragma once

#define FW_VERSION "2.3.0"

// ---------- MQTT topics (full topic = "pet/" PET_ID "/" <suffix>) ----------
#define TOPIC_BASE_PREFIX        "pet/"
// phone -> pet (subscribed QoS1)
#define T_PRESENCE      "presence"
#define T_INBOX_TO      "inbox/to-pet"
#define T_VOICE_TO      "voice/to-pet"
#define T_RECEIPT_TO    "receipt/to-pet"
#define T_LOG_REQ       "log/req"
#define T_INBOX_REQ     "inbox/req"
#define T_CMD           "cmd"
#define T_MB_TO_SUB     "mb/to/#"
// pet -> phone
#define T_ONLINE        "online"
#define T_STATUS        "status"
#define T_INBOX_FROM    "inbox/from-pet"
#define T_VOICE_FROM    "voice/from-pet"
#define T_MB_FROM_PFX   "mb/from/"
#define T_MB_TO_PFX     "mb/to/"
#define T_MB_MISS       "mb/from/_miss"
#define T_MB_RCPT_PFX   "mb/from/_rcpt/"
#define T_RECEIPT       "receipt"
#define T_EVENT         "event"
#define T_LOG           "log"

// ---------- Intervals ----------
// Doubles as heartbeat: PWA marks offline if no status within 30 s.
#define NET_STATUS_PUBLISH_INTERVAL_MS    7000UL
#define NET_WIFI_RECONNECT_MIN_MS         8000UL
#define NET_WIFI_RECONNECT_MAX_MS        60000UL
#define NET_MQTT_RECONNECT_MIN_MS         1000UL
#define NET_MQTT_RECONNECT_MAX_MS        30000UL
#define NET_MQTT_BUFFER_SIZE             4096

// ---------- Time ----------
#define TZ_INFO          "CST-8"
#define NTP_SERVER1      "ntp.aliyun.com"
#define NTP_SERVER2      "pool.ntp.org"
#define QUIET_START_HOUR 23
#define QUIET_END_HOUR   8

// ---------- Voice ----------
#define VOICE_REC_SR         16000
#define VOICE_MAX_MS         20000
#define VOICE_MIN_MS         1000
#define VOICE_BUDGET_BYTES   (900UL * 1024UL)   // LittleFS budget for stored incoming voice
#define VOICE_ASM_TIMEOUT_MS 10000

// ---------- UI ----------
#define UI_HOLD_MS           600
#define UI_DOUBLE_MS         300
#define UI_PAGE_TIMEOUT_MS   20000
#define UI_MENU_TIMEOUT_MS   5000
#define UI_DIM_AFTER_MS      60000
#define UI_DIM_UNREAD_MS     300000   // dim even with unread after 5 min (power)
#define UI_BRIGHT            140
#define UI_DIM               6
#define UI_REMIND_EVERY_MS   30000
#define UI_REMIND_MAX        3

// ---------- Motion (calibration knobs, in g) ----------
#define MOTION_POKE_G        1.4f
#define MOTION_DIZZY_G       2.2f
#define MOTION_DIZZY_MS      300
#define MOTION_POKE_COOLDOWN 2000
#define FACEDOWN_Z           -0.8f
#define FACEDOWN_HOLD_MS     5000

// ---------- Power / OTA / Portal ----------
#define LOW_BATT_PCT         15
#define LOW_BATT_CLEAR_PCT   20
#define LOW_BATT_REMIND_MS   900000UL  // 15 min
#define OTA_MIN_BATT_PCT     30
#define PORTAL_TIMEOUT_MS    300000UL  // 5 min idle auto-exit when WiFi is already saved
#define PUSH_DEFAULT_URL     "https://ziyanzjzj.github.io/m5sticks3-companion/"
#define PUSH_MISS_COOLDOWN_MS 15000UL
