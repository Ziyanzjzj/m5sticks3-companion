// Asynchronous WeChat / Webhook push notifications (PushPlus, Server酱, Bark/Webhook).
// Runs HTTPS POST on a dedicated low-priority FreeRTOS worker task so UI/audio/MQTT never stutter.
#include "app.h"
#include "config.h"
#include "core.h"
#include "net.h"

#ifdef NET_SERIAL_BRIDGE

namespace push {
void begin() {}
void notify(const char* title, const char* body) { (void)title; (void)body; }
bool configured() { return core::parse_push_config(net::cfg().push_token.c_str()).kind != core::PUSH_NONE; }
}  // namespace push

#else

#include <Arduino.h>
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include <string.h>

namespace push {

namespace {

struct PushItem {
  char title[96];
  char body[224];
};

QueueHandle_t g_q = nullptr;

void send_one(const PushItem& item) {
  if (!WiFi.isConnected() || net::portal_active()) {
    Serial.println("[push] skip: wifi offline");
    return;
  }
  const net::NetCfg& cfg = net::cfg();
  core::PushTarget target = core::parse_push_config(cfg.push_token.c_str());
  if (target.kind == core::PUSH_NONE) return;

  const std::string& pwa_url = cfg.push_url.empty() ? std::string(PUSH_DEFAULT_URL) : cfg.push_url;
  std::string payload;
  JsonDocument doc;
  if (target.kind == core::PUSH_PUSHPLUS) {
    doc["token"] = target.token;
    doc["title"] = item.title;
    std::string html = "<p>" + core::html_escape(item.body) + "</p>";
    if (!pwa_url.empty()) {
      html += "<p><a href=\"" + core::html_escape(pwa_url.c_str()) +
              "\">👉 点此打开小分身网页收听 / 回复</a></p>";
    }
    doc["content"] = html;
    doc["template"] = "html";
    serializeJson(doc, payload);
  } else if (target.kind == core::PUSH_SERVERCHAN) {
    doc["title"] = item.title;
    std::string md = item.body;
    if (!pwa_url.empty()) {
      md += "\n\n[👉 点此打开小分身网页收听 / 回复](" + pwa_url + ")";
    }
    doc["desp"] = md;
    serializeJson(doc, payload);
  } else {
    // Generic JSON webhook (compatible with Bark https://api.day.app/<key>)
    doc["title"] = item.title;
    doc["body"] = item.body;
    if (!pwa_url.empty()) doc["url"] = pwa_url;
    serializeJson(doc, payload);
  }

  HTTPClient http;
  http.setTimeout(8000);
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  bool begun = false;
  WiFiClientSecure tls;
  WiFiClient plain;
  if (!strncmp(target.endpoint.c_str(), "https://", 8)) {
    tls.setInsecure();
    tls.setHandshakeTimeout(8);
    tls.setTimeout(8);
    begun = http.begin(tls, target.endpoint.c_str());
  } else {
    plain.setTimeout(8);
    begun = http.begin(plain, target.endpoint.c_str());
  }
  if (!begun) {
    Serial.println("[push] http.begin failed");
    return;
  }
  http.addHeader("Content-Type", "application/json; charset=utf-8");
  int code = http.POST((uint8_t*)payload.data(), payload.size());
  Serial.printf("[push] POST -> %d (%s)\n", code, item.title);
  http.end();
}

void worker_task(void*) {
  PushItem item;
  for (;;) {
    if (xQueueReceive(g_q, &item, portMAX_DELAY) == pdTRUE) {
      send_one(item);
    }
  }
}

}  // namespace

void begin() {
  if (g_q) return;
  g_q = xQueueCreate(4, sizeof(PushItem));
  if (!g_q) return;
  xTaskCreatePinnedToCore(worker_task, "push", 6144, nullptr, 1, nullptr, 0);
}

bool configured() {
  return core::parse_push_config(net::cfg().push_token.c_str()).kind != core::PUSH_NONE;
}

void notify(const char* title, const char* body) {
  if (!g_q || !configured()) return;
  PushItem item = {};
  if (title) strncpy(item.title, title, sizeof(item.title) - 1);
  if (body) strncpy(item.body, body, sizeof(item.body) - 1);
  if (xQueueSend(g_q, &item, 0) != pdTRUE) {
    PushItem drop;
    xQueueReceive(g_q, &drop, 0);
    xQueueSend(g_q, &item, 0);
  }
}

}  // namespace push

#endif
