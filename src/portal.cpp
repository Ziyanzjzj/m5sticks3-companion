// SoftAP captive portal for WiFi (+ optional MQTT) provisioning.
// Runs on demand (unconfigured boot, or STATUS page -> B long-press -> WiFi 配网).
#include "net.h"
#include "config.h"
#include "core.h"

#ifdef NET_SERIAL_BRIDGE

namespace net {
void portal_tick() {}
bool portal_active() { return false; }
void portal_start() {}
void portal_stop() {}
const char* portal_ssid() { return ""; }
const char* portal_ip() { return ""; }
int portal_clients() { return 0; }
}  // namespace net

#else

#include <Arduino.h>
#include <ArduinoJson.h>
#include <DNSServer.h>
#include <WebServer.h>
#include <WiFi.h>
#include <algorithm>
#include <vector>

namespace net {

void on_cfg_changed();

namespace {

bool g_active = false;
char g_ap_ssid[24] = "";
char g_ap_ip[20] = "192.168.4.1";
uint32_t g_last_hit = 0;
uint32_t g_stop_at = 0;

DNSServer* g_dns = nullptr;
WebServer* g_srv = nullptr;

void touch() { g_last_hit = millis(); }

std::string build_page() {
  const NetCfg& c = cfg();
  std::string h;
  h.reserve(4096);
  h += "<!DOCTYPE html><html lang='zh-CN'><head><meta charset='UTF-8'>"
       "<meta name='viewport' content='width=device-width,initial-scale=1'>"
       "<title>小分身 WiFi 配网</title>"
       "<style>"
       "*{box-sizing:border-box}"
       "body{margin:0;padding:16px;font-family:-apple-system,BlinkMacSystemFont,'PingFang SC',sans-serif;"
       "background:#f6eee6;color:#2b2520}"
       ".wrap{max-width:420px;margin:0 auto}"
       ".card{background:#fffaf4;border:2px solid #e4d6c8;border-radius:16px;padding:16px;margin-bottom:14px;"
       "box-shadow:0 3px 0 #e4d6c8}"
       "h1{margin:0 0 4px;font-size:20px} .sub{color:#7a6f66;font-size:13px;margin:0 0 12px}"
       "label{display:block;font-size:13px;color:#6c6056;margin:10px 0 4px}"
       "input{width:100%;height:42px;border:2px solid #e4d6c8;border-radius:10px;padding:0 12px;"
       "font-size:15px;background:#fff;color:#2b2520}"
       ".btn{display:inline-block;border:0;border-radius:12px;padding:11px 16px;font-size:15px;"
       "font-weight:700;cursor:pointer;text-align:center}"
       ".pri{background:#e06a5a;color:#fff;width:100%;margin-top:14px;box-shadow:0 3px 0 #b84d3f}"
       ".gho{background:#efe5da;color:#2b2520;font-size:13px;padding:7px 12px}"
       ".row{display:flex;justify-content:space-between;align-items:center;gap:8px}"
       ".net{display:flex;justify-content:space-between;align-items:center;padding:9px 10px;"
       "border-radius:10px;border:1px solid #eadfd3;margin-top:6px;background:#fff;cursor:pointer}"
       ".net:active{background:#fceae6}"
       ".sig{font-size:12px;color:#7a6f66}"
       ".saved{display:flex;justify-content:space-between;align-items:center;padding:6px 0;"
       "border-bottom:1px dashed #eadfd3;font-size:14px}"
       ".saved:last-child{border-bottom:0}"
       "details{margin-top:12px;border-top:1px dashed #e4d6c8;padding-top:10px}"
       "summary{cursor:pointer;font-size:13px;color:#7a6f66;font-weight:600}"
       "</style></head><body><div class='wrap'>"
       "<div class='card'><h1>🐾 小分身 · WiFi 配网</h1>"
       "<p class='sub'>选一个 WiFi 并填密码即可连网（固件 v" FW_VERSION "）</p>"
       "<div class='row'><b style='font-size:14px'>附近的 WiFi</b>"
       "<button type='button' class='btn gho' onclick='scan()'>刷新</button></div>"
       "<div id='nets'><p class='sub' style='margin:8px 0 0'>正在扫描…</p></div></div>"
       "<div class='card'><form method='POST' action='/save'>"
       "<label>WiFi 名称（SSID）</label>"
       "<input id='ssid' name='ssid' maxlength='32' placeholder='点击上方列表或手动输入' autocomplete='off'>"
       "<label>WiFi 密码</label>"
       "<input id='pass' name='pass' type='password' maxlength='64' placeholder='开放网络可留空'>"
       "<details><summary>高级设置（MQTT / PET_ID，通常无需修改）</summary>"
       "<label>MQTT Host</label><input name='m_host' value='";
  h += core::html_escape(core::is_placeholder_cred(c.mqtt_host.c_str()) ? "" : c.mqtt_host.c_str());
  h += "' placeholder='xxx.s1.eu.hivemq.cloud'>"
       "<label>MQTT Port</label><input name='m_port' type='number' value='";
  h += std::to_string(c.mqtt_port);
  h += "'><label>MQTT 用户名</label><input name='m_user' value='";
  h += core::html_escape(core::is_placeholder_cred(c.mqtt_user.c_str()) ? "" : c.mqtt_user.c_str());
  h += "'><label>MQTT 密码（留空保持不变）</label><input name='m_pass' type='password' placeholder='留空保持原密码'>"
       "<label>PET_ID</label><input name='pet_id' maxlength='23' value='";
  h += core::html_escape(c.pet_id.c_str());
  h += "'><label>微信推送 Token / SendKey（PushPlus 或 Server酱，留空保持不变）</label>"
       "<input name='p_tok' maxlength='240' placeholder='";
  h += core::parse_push_config(c.push_token.c_str()).kind != core::PUSH_NONE ? "已配置（留空保持不变）" : "选填：PushPlus token 或 SCT...";
  h += "'></details>"
       "<button class='btn pri' type='submit'>保存并连接</button></form></div>";

  if (c.n_wifi > 0) {
    h += "<div class='card'><b style='font-size:14px'>已保存的 WiFi（最多 3 个）</b>";
    for (size_t i = 0; i < c.n_wifi; i++) {
      h += "<div class='saved'><span>";
      h += core::html_escape(c.wifi[i].ssid.c_str());
      h += "</span><form method='POST' action='/forget' style='margin:0'>"
           "<input type='hidden' name='idx' value='";
      h += std::to_string(i);
      h += "'><button class='btn gho' type='submit'>删除</button></form></div>";
    }
    h += "</div>";
  }

  h += "<form method='POST' action='/exit' style='text-align:center'>"
       "<button class='btn gho' type='submit'>退出配网模式</button></form>"
       "</div><script>"
       "function pick(s){document.getElementById('ssid').value=s;document.getElementById('pass').focus();}"
       "async function scan(){var el=document.getElementById('nets');el.innerHTML='<p class=sub>正在扫描…</p>';"
       "try{var r=await fetch('/scan');var list=await r.json();if(!list.length){el.innerHTML='<p class=sub>未搜到 WiFi</p>';return;}"
       "el.innerHTML='';list.forEach(function(n){var d=document.createElement('div');d.className='net';"
       "var a=document.createElement('span');a.textContent=(n.enc?'🔒 ':'🔓 ')+n.ssid;"
       "var b=document.createElement('span');b.className='sig';b.textContent=n.rssi+' dBm';"
       "d.appendChild(a);d.appendChild(b);d.onclick=function(){pick(n.ssid);};el.appendChild(d);});"
       "}catch(e){el.innerHTML='<p class=sub>扫描失败，请点刷新</p>';}}scan();"
       "</script></body></html>";
  return h;
}

void handle_root() {
  touch();
  std::string html = build_page();
  g_srv->send(200, "text/html; charset=utf-8", html.c_str());
}

void handle_scan() {
  touch();
  int n = WiFi.scanNetworks(false, false);
  struct Item { String ssid; int rssi; bool enc; };
  std::vector<Item> items;
  for (int i = 0; i < n; i++) {
    String s = WiFi.SSID(i);
    if (!s.length()) continue;
    int r = WiFi.RSSI(i);
    bool enc = WiFi.encryptionType(i) != WIFI_AUTH_OPEN;
    bool found = false;
    for (auto& it : items) {
      if (it.ssid == s) {
        if (r > it.rssi) { it.rssi = r; it.enc = enc; }
        found = true;
        break;
      }
    }
    if (!found) items.push_back({s, r, enc});
  }
  WiFi.scanDelete();
  std::sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return a.rssi > b.rssi; });
  if (items.size() > 15) items.resize(15);

  JsonDocument doc;
  JsonArray arr = doc.to<JsonArray>();
  for (const auto& it : items) {
    JsonObject o = arr.add<JsonObject>();
    o["ssid"] = it.ssid;
    o["rssi"] = it.rssi;
    o["enc"] = it.enc;
  }
  std::string out;
  serializeJson(doc, out);
  g_srv->send(200, "application/json; charset=utf-8", out.c_str());
}

void handle_save() {
  touch();
  String ssid = g_srv->arg("ssid");
  String pass = g_srv->arg("pass");
  ssid.trim();
  if (ssid.length()) save_wifi(ssid.c_str(), pass.c_str());

  String m_host = g_srv->arg("m_host");
  String m_port = g_srv->arg("m_port");
  String m_user = g_srv->arg("m_user");
  String m_pass = g_srv->arg("m_pass");
  String pet_id = g_srv->arg("pet_id");
  m_host.trim(); m_user.trim(); pet_id.trim();
  uint16_t port = (uint16_t)m_port.toInt();
  if (m_host.length() || m_user.length() || m_pass.length() || pet_id.length() || port) {
    save_mqtt(m_host.c_str(), port, m_user.c_str(), m_pass.c_str(), pet_id.c_str());
  }
  String p_tok = g_srv->arg("p_tok");
  p_tok.trim();
  if (p_tok.length()) save_push(p_tok.c_str(), nullptr);

  g_srv->send(200, "text/html; charset=utf-8",
              "<!DOCTYPE html><meta charset='UTF-8'><meta name='viewport' content='width=device-width,initial-scale=1'>"
              "<body style='font-family:sans-serif;background:#f6eee6;color:#2b2520;padding:32px;text-align:center'>"
              "<h2>✅ 已保存</h2><p>小分身正在退出热点并连接 WiFi，可以关闭此页面了。</p></body>");
  g_stop_at = millis() + 1500;
}

void handle_forget() {
  touch();
  int idx = g_srv->arg("idx").toInt();
  if (idx >= 0) remove_wifi((size_t)idx);
  g_srv->sendHeader("Location", "/");
  g_srv->send(303, "text/plain", "");
}

void handle_exit() {
  touch();
  g_srv->send(200, "text/html; charset=utf-8",
              "<!DOCTYPE html><meta charset='UTF-8'><meta name='viewport' content='width=device-width,initial-scale=1'>"
              "<body style='font-family:sans-serif;background:#f6eee6;color:#2b2520;padding:32px;text-align:center'>"
              "<h2>已退出配网模式</h2><p>可以关闭此页面。</p></body>");
  g_stop_at = millis() + 800;
}

void handle_redirect() {
  touch();
  String url = String("http://") + g_ap_ip + "/";
  g_srv->sendHeader("Location", url, true);
  g_srv->send(302, "text/plain", "");
}

}  // namespace

bool portal_active() { return g_active; }
const char* portal_ssid() { return g_ap_ssid; }
const char* portal_ip() { return g_ap_ip; }
int portal_clients() { return g_active ? (int)WiFi.softAPgetStationNum() : 0; }

void portal_start() {
  if (g_active) return;
  uint64_t mac = ESP.getEfuseMac();
  snprintf(g_ap_ssid, sizeof g_ap_ssid, "Buddy-%04X", (unsigned)((mac >> 32) & 0xFFFF));

  WiFi.disconnect(true);
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(g_ap_ssid);  // open AP for effortless phone connection
  IPAddress ip = WiFi.softAPIP();
  snprintf(g_ap_ip, sizeof g_ap_ip, "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);

  g_dns = new DNSServer();
  g_dns->setErrorReplyCode(DNSReplyCode::NoError);
  g_dns->start(53, "*", ip);

  g_srv = new WebServer(80);
  g_srv->on("/", HTTP_GET, handle_root);
  g_srv->on("/scan", HTTP_GET, handle_scan);
  g_srv->on("/save", HTTP_POST, handle_save);
  g_srv->on("/forget", HTTP_POST, handle_forget);
  g_srv->on("/exit", HTTP_POST, handle_exit);
  // Captive portal probe routes (iOS / Android / Windows)
  g_srv->on("/generate_204", HTTP_GET, handle_redirect);
  g_srv->on("/hotspot-detect.html", HTTP_GET, handle_redirect);
  g_srv->on("/fwlink", HTTP_GET, handle_redirect);
  g_srv->on("/connecttest.txt", HTTP_GET, handle_redirect);
  g_srv->on("/ncsi.txt", HTTP_GET, handle_redirect);
  g_srv->onNotFound(handle_redirect);
  g_srv->begin();

  g_active = true;
  g_stop_at = 0;
  g_last_hit = millis();
  Serial.printf("[portal] AP '%s' up at %s\n", g_ap_ssid, g_ap_ip);
}

void portal_stop() {
  if (!g_active) return;
  g_active = false;
  g_stop_at = 0;
  if (g_srv) { g_srv->stop(); delete g_srv; g_srv = nullptr; }
  if (g_dns) { g_dns->stop(); delete g_dns; g_dns = nullptr; }
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  on_cfg_changed();
  Serial.println("[portal] stopped");
}

void portal_tick() {
  if (!g_active) return;
  if (g_dns) g_dns->processNextRequest();
  if (g_srv) g_srv->handleClient();
  uint32_t now = millis();
  if (g_stop_at && (int32_t)(now - g_stop_at) >= 0) {
    portal_stop();
    return;
  }
  // Auto-exit after idle timeout only when at least one WiFi is already saved
  if (wifi_configured() && !g_stop_at && now - g_last_hit >= PORTAL_TIMEOUT_MS) {
    Serial.println("[portal] idle timeout, returning to STA");
    portal_stop();
  }
}

}  // namespace net

#endif
