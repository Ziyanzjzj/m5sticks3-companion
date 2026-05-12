// Network layer implementation. See net.h for the public interface.
//
// Design notes:
//  - WiFi + MQTT both have their own exponential-backoff reconnect loops.
//  - We never block in begin(); tick() drives everything.
//  - Subscriptions are stored in a small static table so we can re-subscribe
//    after every MQTT reconnect.
//  - All topics are prefixed with "pet/<PET_ID>/" via mkTopic().
#include "net.h"

#include <M5Unified.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <string.h>

#include "config.h"
#include "secrets.h"

namespace net {

namespace {

// ---- subscription table ----
struct Sub {
  const char* suffix;   // points to caller-owned static string (suffix literal)
  Handler     handler;
};
constexpr size_t kMaxSubs = 8;
Sub g_subs[kMaxSubs];
size_t g_n_subs = 0;

// ---- runtime state ----
WiFiClientSecure g_tls;
PubSubClient     g_mqtt(g_tls);

bool     g_wifi_started   = false;
uint32_t g_wifi_next_try  = 0;
uint32_t g_wifi_backoff   = NET_WIFI_RECONNECT_MIN_MS;

uint32_t g_mqtt_next_try  = 0;
uint32_t g_mqtt_backoff   = NET_MQTT_RECONNECT_MIN_MS;

uint32_t g_status_next_pub = 0;
uint32_t g_boot_millis     = 0;

// Buffer for assembled topics: "pet/" + PET_ID + "/" + suffix + '\0'.
// Suffix max ~32 chars in practice; 96 bytes is plenty.
constexpr size_t kTopicBufLen = 96;

void mkTopic(const char* suffix, char* out, size_t out_len) {
  // We deliberately avoid String to keep allocator pressure low on a
  // PSRAM-but-tight-RAM device.
  snprintf(out, out_len, "%s%s/%s", TOPIC_BASE_PREFIX, PET_ID, suffix);
}

// MQTT incoming callback: route topic -> handler by exact-match on the suffix.
void onMqttMessage(char* topic, byte* payload, unsigned int len) {
  // Expected: "pet/<PET_ID>/<suffix>". Skip the known prefix.
  static const size_t prefix_len =
      strlen(TOPIC_BASE_PREFIX) + strlen(PET_ID) + 1 /* '/' */;
  if (strlen(topic) <= prefix_len) return;
  const char* suffix = topic + prefix_len;

  for (size_t i = 0; i < g_n_subs; ++i) {
    if (strcmp(g_subs[i].suffix, suffix) == 0) {
      if (g_subs[i].handler) {
        g_subs[i].handler(reinterpret_cast<const uint8_t*>(payload), len);
      }
      return;
    }
  }
}

void subscribeAll() {
  char buf[kTopicBufLen];
  for (size_t i = 0; i < g_n_subs; ++i) {
    mkTopic(g_subs[i].suffix, buf, sizeof(buf));
    g_mqtt.subscribe(buf);
  }
}

void publishStatus() {
  StaticJsonDocument<192> doc;
  doc["wifi"]    = WiFi.isConnected();
  doc["mqtt"]    = g_mqtt.connected();
  doc["rssi"]    = WiFi.isConnected() ? WiFi.RSSI() : 0;
  doc["battery"] = (int)M5.Power.getBatteryLevel();
  doc["uptime"]  = (uint32_t)((millis() - g_boot_millis) / 1000);
  doc["pet_id"]  = PET_ID;

  char out[192];
  size_t n = serializeJson(doc, out, sizeof(out));
  if (n == 0 || n >= sizeof(out)) return;
  publish_json(TOPIC_SUFFIX_STATUS, out);
}

void tickWifi() {
  if (WiFi.isConnected()) {
    g_wifi_backoff = NET_WIFI_RECONNECT_MIN_MS;  // reset backoff on success
    return;
  }
  const uint32_t now = millis();
  if (now < g_wifi_next_try) return;

  if (!g_wifi_started) {
    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(true);
    WiFi.begin(WIFI_SSID, WIFI_PASS);
    g_wifi_started = true;
  } else {
    // Force a retry: disconnect+begin gives us a fresh DHCP attempt.
    WiFi.disconnect();
    WiFi.begin(WIFI_SSID, WIFI_PASS);
  }

  g_wifi_next_try = now + g_wifi_backoff;
  g_wifi_backoff = g_wifi_backoff * 2;
  if (g_wifi_backoff > NET_WIFI_RECONNECT_MAX_MS) {
    g_wifi_backoff = NET_WIFI_RECONNECT_MAX_MS;
  }
}

void tickMqtt() {
  if (!WiFi.isConnected()) return;
  if (g_mqtt.connected()) {
    g_mqtt.loop();
    g_mqtt_backoff = NET_MQTT_RECONNECT_MIN_MS;
    return;
  }
  const uint32_t now = millis();
  if (now < g_mqtt_next_try) return;

  // Unique client id helps if device gets reset mid-session.
  String cid = String("pet-") + PET_ID + "-" + WiFi.macAddress();
  bool ok = g_mqtt.connect(cid.c_str(), MQTT_USER, MQTT_PASS);
  if (ok) {
    subscribeAll();
  } else {
    g_mqtt_next_try = now + g_mqtt_backoff;
    g_mqtt_backoff = g_mqtt_backoff * 2;
    if (g_mqtt_backoff > NET_MQTT_RECONNECT_MAX_MS) {
      g_mqtt_backoff = NET_MQTT_RECONNECT_MAX_MS;
    }
  }
}

}  // namespace

// ---------------- public API ----------------

void begin() {
  g_boot_millis = millis();

  // MVP: skip cert validation. Replace with setCACert(...) before shipping.
  g_tls.setInsecure();

  g_mqtt.setServer(MQTT_HOST, MQTT_PORT);
  g_mqtt.setBufferSize(NET_MQTT_BUFFER_SIZE);
  g_mqtt.setCallback(onMqttMessage);
  // Try first attempts immediately.
  g_wifi_next_try   = 0;
  g_mqtt_next_try   = 0;
  g_status_next_pub = 0;
}

void tick() {
  tickWifi();
  tickMqtt();

  // Periodic status publish (only when MQTT is up).
  const uint32_t now = millis();
  if (g_mqtt.connected() && now >= g_status_next_pub) {
    publishStatus();
    g_status_next_pub = now + NET_STATUS_PUBLISH_INTERVAL_MS;
  }
}

bool publish(const char* topic_suffix,
             const uint8_t* data,
             size_t len,
             bool retain) {
  if (!g_mqtt.connected()) return false;
  char buf[kTopicBufLen];
  mkTopic(topic_suffix, buf, sizeof(buf));
  return g_mqtt.publish(buf, data, (unsigned int)len, retain);
}

bool publish_json(const char* topic_suffix, const char* json) {
  if (!g_mqtt.connected()) return false;
  char buf[kTopicBufLen];
  mkTopic(topic_suffix, buf, sizeof(buf));
  return g_mqtt.publish(buf, json);
}

void on(const char* topic_suffix, Handler h) {
  // Replace existing entry if suffix already registered.
  for (size_t i = 0; i < g_n_subs; ++i) {
    if (strcmp(g_subs[i].suffix, topic_suffix) == 0) {
      g_subs[i].handler = h;
      // If we're already connected, make sure we are subscribed.
      if (g_mqtt.connected()) {
        char buf[kTopicBufLen];
        mkTopic(topic_suffix, buf, sizeof(buf));
        g_mqtt.subscribe(buf);
      }
      return;
    }
  }
  if (g_n_subs >= kMaxSubs) return;  // silently drop; bump kMaxSubs if needed
  g_subs[g_n_subs].suffix  = topic_suffix;
  g_subs[g_n_subs].handler = h;
  ++g_n_subs;

  if (g_mqtt.connected()) {
    char buf[kTopicBufLen];
    mkTopic(topic_suffix, buf, sizeof(buf));
    g_mqtt.subscribe(buf);
  }
}

Status status() {
  Status s{};
  s.wifi_connected = WiFi.isConnected();
  s.mqtt_connected = g_mqtt.connected();
  s.rssi           = s.wifi_connected ? (int8_t)WiFi.RSSI() : 0;
  s.battery_pct    = (uint8_t)M5.Power.getBatteryLevel();
  s.uptime_sec     = (uint32_t)((millis() - g_boot_millis) / 1000);
  return s;
}

}  // namespace net
