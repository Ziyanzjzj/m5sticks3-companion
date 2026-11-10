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

}  // namespace net
