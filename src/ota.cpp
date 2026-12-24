// HTTP(S) OTA firmware update (triggered via MQTT cmd {"cmd":"ota","url":"..."}).
// Executes from main loop (never inside MQTT callback) with battery guard and live UI.
#include "app.h"
#include "audio.h"
#include "config.h"
#include "core.h"

#include <M5Unified.h>
#include <string.h>

#ifdef NET_SERIAL_BRIDGE

namespace ota {
void request(const char* url) {
  (void)url;
  Serial.println("[ota] unavailable in serial-bridge build");
  ui::toast("串口模式不支持OTA", 3000);
}
void tick() {}
bool active() { return false; }
}  // namespace ota

#else

#include <Arduino.h>
#include <HTTPUpdate.h>
#include <Update.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>

namespace ota {

namespace {
bool g_pending = false;
bool g_active = false;
char g_url[260] = "";
int  g_last_pct = -1;
}  // namespace

bool active() { return g_active; }

void request(const char* url) {
  if (g_pending || g_active) return;
  if (!core::valid_ota_url(url)) {
    Serial.println("[ota] rejected invalid url");
    ui::toast("升级链接无效", 3000);
    return;
  }
  bool chg = M5.Power.isCharging() == m5::Power_Class::is_charging;
  int pct = M5.Power.getBatteryLevel();
  if (!chg && pct >= 0 && pct < OTA_MIN_BATT_PCT) {
    Serial.printf("[ota] rejected: battery %d%% < %d%%\n", pct, OTA_MIN_BATT_PCT);
    ui::toast("电量低 请插电升级", 4000);
    return;
  }
  strncpy(g_url, url, sizeof(g_url) - 1);
  g_url[sizeof(g_url) - 1] = 0;
  g_pending = true;
  Serial.printf("[ota] queued %s\n", g_url);
}

void tick() {
  if (!g_pending) return;
  g_pending = false;
  if (!WiFi.isConnected()) {
    ui::toast("未连WiFi 无法升级", 3000);
    return;
  }
  g_active = true;
  g_last_pct = -1;
  inbox::stop_play();
  audio::stop_record_stream();
  ui::wake();
  ui::draw_ota(0, "正在连接服务器...");

  Update.onProgress([](size_t cur, size_t total) {
    if (!total) return;
    int pct = (int)((uint64_t)cur * 100 / total);
    if (pct > 100) pct = 100;
    if (pct >= g_last_pct + 2 || pct == 100) {
      g_last_pct = pct;
      ui::draw_ota(pct, "下载中 请勿断电");
    }
  });

  httpUpdate.rebootOnUpdate(false);
  httpUpdate.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);

  t_httpUpdate_return res;
  if (!strncmp(g_url, "https://", 8)) {
    WiFiClientSecure client;
    client.setInsecure();
    client.setTimeout(15);
    res = httpUpdate.update(client, g_url);
  } else {
    WiFiClient client;
    client.setTimeout(15);
    res = httpUpdate.update(client, g_url);
  }

  g_active = false;
  if (res == HTTP_UPDATE_OK) {
    Serial.println("[ota] success, rebooting");
    ui::draw_ota(100, "升级成功 重启中...");
    delay(1000);
    ESP.restart();
  } else if (res == HTTP_UPDATE_NO_UPDATES) {
    Serial.println("[ota] no updates");
    ui::toast("已是最新版本", 3000);
  } else {
    Serial.printf("[ota] failed (%d): %s\n", httpUpdate.getLastError(),
                  httpUpdate.getLastErrorString().c_str());
    ui::toast("固件升级失败", 4000);
  }
}

}  // namespace ota

#endif
