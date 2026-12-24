// Firmware entry point: long-distance companion (docs/07-companion-protocol.md).
// Modules: net (WiFi/MQTT/NTP), audio (half-duplex I/O task), buddy (avatar),
// store/inbox/pet/ui (app.h).
#include <M5Unified.h>

#include "app.h"
#include "audio.h"
#include "buddy.h"
#include "net.h"

void setup() {
  auto cfg = M5.config();
  M5.begin(cfg);
  Serial.setRxBufferSize(16384);   // serial-bridge test transport (env:bridge)
  Serial.setTxBufferSize(4096);
  Serial.begin(115200);
  M5.Display.setRotation(0);          // portrait, USB-C / button A at bottom
  M5.Display.fillScreen(0x0000);

  store::begin();
  net::begin();
  push::begin();
  buddy::begin();
  audio::begin();
  pet::begin();
  inbox::begin();
  ui::begin();
  Serial.printf("[main] boot ok, heap %u psram %u\n", (unsigned)ESP.getFreeHeap(),
                (unsigned)ESP.getFreePsram());
}

void loop() {
  M5.update();
  net::tick();
  ota::tick();
  audio::tick();
  pet::tick();
  inbox::tick();
  ui::tick();
  // idle & dimmed: nap longer (MQTT keepalive/audio unaffected; audio has its own task)
  delay(ui::dimmed() && !audio::is_playing() && !inbox::recording() && !inbox::sending() &&
                !net::portal_active()
            ? 20
            : 2);
}
