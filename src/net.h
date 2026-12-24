// Network layer: WiFi + MQTT (TLS) + NTP + retained status heartbeat.
// Contract §1: fixed clientId pet-<PET_ID>, cleanSession=false, QoS1 subs,
// LWT online="0", retained status every 7 s.
// All functions are main-loop only.
#pragma once

#include <stdint.h>
#include <stddef.h>
#include <functional>
#include <string>

namespace net {

void begin();
void tick();
bool connected();
int  rssi();

// Publish immediately (binary). Returns false if not connected / failed.
bool publish(const char* topic_suffix, const uint8_t* data, size_t len, bool retain = false);

// Queue a text/JSON publish; drained in tick() once connected. Safe to call
// from inside MQTT handlers (PubSubClient shares one buffer for rx and tx).
void post(const char* topic_suffix, const std::string& payload, bool retain = false);
bool outbox_empty();

using Handler = std::function<void(const uint8_t*, size_t)>;
// Register a handler for "pet/<PET_ID>/<suffix>" (QoS1, re-subscribed on reconnect).
void on(const char* topic_suffix, Handler h);

// Status JSON producer; published retained every 7 s and on status_now().
void status_builder(std::function<std::string()> fn);
void status_now();

// ---------- Runtime config (NVS + secrets.h fallback) & SoftAP portal ----------
struct WifiCred { std::string ssid, pass; };
struct NetCfg {
  static constexpr size_t MAX_WIFI = 3;
  WifiCred wifi[MAX_WIFI];
  size_t n_wifi = 0;
  std::string mqtt_host, mqtt_user, mqtt_pass, pet_id;
  uint16_t mqtt_port = 8883;
  std::string push_token, push_url;
};

const NetCfg& cfg();
bool wifi_configured();
bool mqtt_configured();
const char* active_ssid();
const char* active_pet_id();
void save_wifi(const char* ssid, const char* pass);
void remove_wifi(size_t idx);
void save_mqtt(const char* host, uint16_t port, const char* user, const char* pass, const char* pet_id);
void save_push(const char* token, const char* url = nullptr);

bool portal_active();
void portal_start();
void portal_stop();
const char* portal_ssid();
const char* portal_ip();
int  portal_clients();

}  // namespace net
