// Copy this file to src/secrets.h and fill in your real credentials.
// secrets.h is gitignored.
#pragma once

// ---- WiFi ----
#define WIFI_SSID        "your-ssid"
#define WIFI_PASS        "your-password"

// ---- MQTT broker (e.g. HiveMQ Cloud Free) ----
#define MQTT_HOST        "xxxxxxxx.s1.eu.hivemq.cloud"
#define MQTT_PORT        8883                 // TLS
#define MQTT_USER        "your-mqtt-user"
#define MQTT_PASS        "your-mqtt-pass"

// ---- Pet identity (becomes part of every topic, e.g. pet/<PET_ID>/cmd) ----
#define PET_ID           "puppy01"

// ---- Optional WeChat Push (PushPlus token, Server酱 SCT... SendKey, or Webhook URL) ----
// Leave empty to configure later via PWA "设备" page or SoftAP portal (192.168.4.1).
#define PUSH_TOKEN       ""
