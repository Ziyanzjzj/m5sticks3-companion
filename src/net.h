// Network layer: WiFi + MQTT + status reporting.
// Owns reconnection backoff, topic prefix expansion and the periodic status
// publish. Higher layers (main.cpp, buddy, audio) just call publish*() and
// register handlers via on().
#pragma once

#include <stdint.h>
#include <stddef.h>
#include <functional>

namespace net {

struct Status {
  bool     wifi_connected;
  bool     mqtt_connected;
  int8_t   rssi;          // dBm; 0 if WiFi down
  uint8_t  battery_pct;   // 0..100, from M5.Power.getBatteryLevel()
  uint32_t uptime_sec;
};

// Set up WiFi + MQTT. Non-blocking: actual connection happens inside tick().
void begin();

// Drive the state machine. Call from loop() every iteration.
void tick();

// Publish raw bytes to "pet/<PET_ID>/<topic_suffix>".
// Returns true on success (MQTT was connected and PubSubClient accepted it).
bool publish(const char* topic_suffix,
             const uint8_t* data,
             size_t len,
             bool retain = false);

// Convenience wrapper for null-terminated JSON / text payloads.
bool publish_json(const char* topic_suffix, const char* json);

// Callback signature for incoming messages.
using Handler = std::function<void(const uint8_t*, size_t)>;

// Register a handler for "pet/<PET_ID>/<topic_suffix>".
// Subscribing happens automatically the next time MQTT (re)connects.
// Calling on() multiple times for the same suffix replaces the previous handler.
void on(const char* topic_suffix, Handler h);

// Snapshot of current connectivity / health.
Status status();

}  // namespace net
