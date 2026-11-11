// Network layer implementation. See net.h.
#include "net.h"

#include <M5Unified.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <PubSubClient.h>
#include <time.h>
#include <deque>
#include <string.h>

#include "config.h"
#include "secrets.h"

namespace net {

namespace {

struct Sub { const char* suffix; Handler handler; };
constexpr size_t kMaxSubs = 8;
Sub g_subs[kMaxSubs];
size_t g_n_subs = 0;

struct Out { const char* suffix; std::string payload; bool retain; };
std::deque<Out> g_outbox;
constexpr size_t kOutboxMax = 48;

WiFiClientSecure g_tls;
PubSubClient     g_mqtt(g_tls);

bool     g_wifi_started  = false;
bool     g_ntp_started   = false;
uint32_t g_wifi_next_try = 0;
uint32_t g_wifi_backoff  = NET_WIFI_RECONNECT_MIN_MS;
uint32_t g_mqtt_next_try = 0;
uint32_t g_mqtt_backoff  = NET_MQTT_RECONNECT_MIN_MS;
uint32_t g_status_next   = 0;
std::function<std::string()> g_status_fn;

constexpr size_t kTopicBufLen = 96;
void mkTopic(const char* suffix, char* out, size_t n) {
  snprintf(out, n, "%s%s/%s", TOPIC_BASE_PREFIX, PET_ID, suffix);
}

void onMqttMessage(char* topic, byte* payload, unsigned int len) {
  static const size_t prefix_len = strlen(TOPIC_BASE_PREFIX) + strlen(PET_ID) + 1;
  if (strlen(topic) <= prefix_len) return;
  const char* suffix = topic + prefix_len;
  for (size_t i = 0; i < g_n_subs; ++i) {
    if (strcmp(g_subs[i].suffix, suffix) == 0) {
      if (g_subs[i].handler) g_subs[i].handler(payload, len);
      return;
    }
  }
}

void subscribeAll() {
  char buf[kTopicBufLen];
  for (size_t i = 0; i < g_n_subs; ++i) {
    mkTopic(g_subs[i].suffix, buf, sizeof(buf));
    g_mqtt.subscribe(buf, 1);
  }
}

void tickWifi() {
  if (WiFi.isConnected()) {
    g_wifi_backoff = NET_WIFI_RECONNECT_MIN_MS;
    if (!g_ntp_started) {
      configTzTime(TZ_INFO, NTP_SERVER1, NTP_SERVER2);
      g_ntp_started = true;
    }
    return;
  }
  const uint32_t now = millis();
  if ((int32_t)(now - g_wifi_next_try) < 0) return;
  if (!g_wifi_started) {
    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(true);
    WiFi.begin(WIFI_SSID, WIFI_PASS);
    g_wifi_started = true;
  } else {
    WiFi.disconnect();
    WiFi.begin(WIFI_SSID, WIFI_PASS);
  }
  g_wifi_next_try = now + g_wifi_backoff;
  g_wifi_backoff = min<uint32_t>(g_wifi_backoff * 2, NET_WIFI_RECONNECT_MAX_MS);
}

void tickMqtt() {
  if (!WiFi.isConnected()) return;
  if (g_mqtt.connected()) {
    // PubSubClient handles one packet per loop(); drain bursts (voice chunks).
    for (int i = 0; i < 8 && g_mqtt.loop() && g_tls.available(); i++) {}
    g_mqtt_backoff = NET_MQTT_RECONNECT_MIN_MS;
    return;
  }
  const uint32_t now = millis();
  if ((int32_t)(now - g_mqtt_next_try) < 0) return;

  char cid[48], will[kTopicBufLen];
  snprintf(cid, sizeof cid, "pet-%s", PET_ID);
  mkTopic(T_ONLINE, will, sizeof will);
  Serial.printf("[net] mqtt connecting as %s\n", cid);
  bool ok = g_mqtt.connect(cid, MQTT_USER, MQTT_PASS, will, 1, true, "0", false /*cleanSession*/);
  if (ok) {
    Serial.println("[net] mqtt connected");
    g_mqtt.publish(will, "1", true);
    subscribeAll();
    g_status_next = 0;
  } else {
    Serial.printf("[net] mqtt connect failed rc=%d\n", g_mqtt.state());
    g_mqtt_next_try = now + g_mqtt_backoff;
    g_mqtt_backoff = min<uint32_t>(g_mqtt_backoff * 2, NET_MQTT_RECONNECT_MAX_MS);
  }
}

void drainOutbox() {
  // A few per tick keeps the UI responsive during bursts (e.g. log paging).
  for (int i = 0; i < 4 && !g_outbox.empty() && connected(); i++) {
    Out& o = g_outbox.front();
    if (!publish(o.suffix, (const uint8_t*)o.payload.data(), o.payload.size(), o.retain)) return;
    g_outbox.pop_front();
  }
}


#ifdef NET_SERIAL_BRIDGE
// Test transport (env:bridge): MQTT frames tunnelled over USB-CDC to
// tools/device-probe/bridge.js, which holds the real broker connection.
// Frame: "\0PKT" | flags u8 (bit0 retain, dev->host only) | sfx_len u8 | sfx |
//        len u16 LE | payload. Log text never contains NUL, so frames and
//        Serial logs share the port. "_time" frames set the clock + keep alive;
//        "_hello" = bridge (re)connected to the broker (like an MQTT reconnect).
uint8_t* g_rx = nullptr;
size_t g_rx_n = 0;
constexpr size_t kRxCap = 8192;
uint32_t g_bridge_seen = 0;
bool g_bridge_up = false, g_bridge_any = false;

void bridgeDispatch(const char* sfx, const uint8_t* p, size_t n) {
  g_bridge_seen = millis();
  g_bridge_any = true;
  if (!strcmp(sfx, "_hello")) { g_bridge_up = false; return; }   // new broker session: re-announce
  if (!strcmp(sfx, "_time")) {
    char b[16] = {0};
    memcpy(b, p, n < 15 ? n : 15);
    struct timeval tv = {(time_t)atol(b), 0};
    if (tv.tv_sec > 1700000000 && labs((long)(time(nullptr) - tv.tv_sec)) > 2) settimeofday(&tv, nullptr);
    return;
  }
  for (size_t i = 0; i < g_n_subs; ++i)
    if (!strcmp(g_subs[i].suffix, sfx)) { if (g_subs[i].handler) g_subs[i].handler(p, n); return; }
}

void tickBridge() {
  if (!g_rx) { g_rx = (uint8_t*)ps_malloc(kRxCap); setenv("TZ", TZ_INFO, 1); tzset(); }
  int avail = Serial.available();
  while (avail > 0 && g_rx_n < kRxCap) {
    int r = Serial.read(g_rx + g_rx_n, min<size_t>(avail, kRxCap - g_rx_n));
    if (r <= 0) break;
    g_rx_n += r;
    avail = Serial.available();
  }
  for (;;) {
    size_t i = 0;   // resync to magic
    while (i + 4 <= g_rx_n && memcmp(g_rx + i, "\0PKT", 4)) i++;
    if (i) { memmove(g_rx, g_rx + i, g_rx_n - i); g_rx_n -= i; }
    if (g_rx_n < 6) break;
    size_t sl = g_rx[4];
    if (g_rx_n < 5 + sl + 2) break;
    size_t pl = g_rx[5 + sl] | (g_rx[6 + sl] << 8);
    size_t tot = 7 + sl + pl;
    if (tot > kRxCap) { g_rx_n = 0; break; }
    if (g_rx_n < tot) break;
    char sfx[40] = {0};
    memcpy(sfx, g_rx + 5, sl < 39 ? sl : 39);
    bridgeDispatch(sfx, g_rx + 7 + sl, pl);
    memmove(g_rx, g_rx + tot, g_rx_n - tot);
    g_rx_n -= tot;
  }
  bool up = g_bridge_any && millis() - g_bridge_seen < 15000;
  if (up && !g_bridge_up) {
    g_bridge_up = true;
    Serial.println("[net] bridge up");
    publish(T_ONLINE, (const uint8_t*)"1", 1, true);
    g_status_next = 0;
  }
  if (!up) g_bridge_up = false;
}
#endif
}  // namespace

void begin() {
  g_tls.setHandshakeTimeout(10);   // s: bound TLS connect so the UI never freezes long
  g_tls.setTimeout(10);            // s: socket read/write
  g_tls.setInsecure();   // ponytail: no cert pinning; add setCACert(ISRG root) when it matters
  g_mqtt.setServer(MQTT_HOST, MQTT_PORT);
  g_mqtt.setBufferSize(NET_MQTT_BUFFER_SIZE);
  g_mqtt.setKeepAlive(30);
  g_mqtt.setSocketTimeout(10);
  g_mqtt.setCallback(onMqttMessage);
}

void tick() {
  static uint32_t dbg = 0;
  if (millis() - dbg >= 30000) {
    dbg = millis();
    Serial.printf("[net] wifi=%d rssi=%d mqtt=%d heap=%u psram=%u\n", (int)WiFi.status(),
                  rssi(), (int)connected(), (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getFreePsram());
  }
#ifdef NET_SERIAL_BRIDGE
  tickBridge();
#else
  tickWifi();
  tickMqtt();
#endif
  if (!connected()) return;
  drainOutbox();
  const uint32_t now = millis();
  if (g_status_fn && (int32_t)(now - g_status_next) >= 0) {
    std::string s = g_status_fn();
    publish(T_STATUS, (const uint8_t*)s.data(), s.size(), true);
    g_status_next = now + NET_STATUS_PUBLISH_INTERVAL_MS;
  }
}

#ifdef NET_SERIAL_BRIDGE
bool connected() { return g_bridge_up; }
int rssi() { return 0; }
bool publish(const char* suffix, const uint8_t* data, size_t len, bool retain) {
  if (!g_bridge_up || len > 0xFFFF) return false;
  uint8_t sl = strlen(suffix);
  uint8_t hdr[6 + 40] = {0, 'P', 'K', 'T', (uint8_t)(retain ? 1 : 0), sl};
  memcpy(hdr + 6, suffix, sl);
  hdr[6 + sl] = len & 0xFF;
  hdr[7 + sl] = len >> 8;
  Serial.write(hdr, 8 + sl);
  Serial.write(data, len);
  return true;
}
#else
bool connected() { return g_mqtt.connected(); }
int rssi() { return WiFi.isConnected() ? WiFi.RSSI() : 0; }

bool publish(const char* suffix, const uint8_t* data, size_t len, bool retain) {
  if (!g_mqtt.connected()) return false;
  char buf[kTopicBufLen];
  mkTopic(suffix, buf, sizeof(buf));
  return g_mqtt.publish(buf, data, (unsigned int)len, retain);
}
#endif

void post(const char* suffix, const std::string& payload, bool retain) {
  if (g_outbox.size() >= kOutboxMax) {
    // drop the oldest event first: events are re-fetchable via log/req, receipts are not
    auto it = g_outbox.begin();
    while (it != g_outbox.end() && strcmp(it->suffix, T_EVENT)) ++it;
    g_outbox.erase(it != g_outbox.end() ? it : g_outbox.begin());
  }
  g_outbox.push_back({suffix, payload, retain});
}

bool outbox_empty() { return g_outbox.empty(); }

void on(const char* suffix, Handler h) {
  for (size_t i = 0; i < g_n_subs; ++i)
    if (strcmp(g_subs[i].suffix, suffix) == 0) { g_subs[i].handler = h; return; }
  if (g_n_subs >= kMaxSubs) return;
  g_subs[g_n_subs++] = {suffix, h};
  if (g_mqtt.connected()) {
    char buf[kTopicBufLen];
    mkTopic(suffix, buf, sizeof(buf));
    g_mqtt.subscribe(buf, 1);
  }
}

void status_builder(std::function<std::string()> fn) { g_status_fn = fn; }
void status_now() { g_status_next = millis(); }

}  // namespace net
