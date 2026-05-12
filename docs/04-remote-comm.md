# 远程通信方案（电子宠物狗 ↔ 手机）

需求：
1. 手机能给狗发"消息"（文字提醒、表情指令等）。
2. 狗能给手机发"消息"（状态、提醒、想念）。
3. 双方能互发**语音**（PCM 流，约 32 KB/s）。

## 方案对比

| 方案 | 双向 | 语音可行 | 上云 | 手机端工作量 | 适合阶段 |
|---|---|---|---|---|---|
| **A. WiFi + MQTT broker** | ✅ | ✅ | 需要一个 broker | 小（用现成 MQTT app） | **MVP 推荐** |
| B. WiFi + 自建 HTTP/WebSocket | ✅ | ✅ | 需自己写服务端 | 中（建议写小 app） | 长期 |
| C. BLE 直连手机 | ✅ | △（带宽紧） | 不上云 | 大（必须写 App） | 不推荐 |
| D. ESP-NOW | ✅ | ✅ | 不上云 | 不可（手机不支持） | 排除 |

## 方案 A：WiFi + MQTT（推荐 MVP）

### 架构

```
[ 狗 (StickS3) ]  ──MQTT pub/sub──┐
                                  │
                              [ MQTT Broker ]
                                  │
[ 手机 (MQTT App) ]──MQTT pub/sub─┘
```

### Broker 选择

| Broker | 形式 | 成本 | 适合 |
|---|---|---|---|
| **HiveMQ Cloud Free** | 公网托管 | 免费（25 设备） | **MVP 首选** |
| EMQX Cloud Serverless | 公网托管 | 免费额度 | 备选 |
| Mosquitto 自建 | 树莓派 / NAS / VPS | 自建 | 长期 |
| 公网 `test.mosquitto.org` | 公开测试 | 免费 | 仅调试，不要放真实数据 |

### 手机端 App

不需要自己写——用现成 MQTT 客户端就够 MVP：

- **iOS**：[IoT MQTT Panel](https://apps.apple.com/app/iot-mqtt-panel/id1591990401)、[MQTTAnalyzer](https://apps.apple.com/app/mqtt-analyzer/id1278473815)
- **Android**：[IoT MQTT Panel](https://play.google.com/store/apps/details?id=snr.lab.iotmqttpanel.prod)、[MQTT Dash](https://play.google.com/store/apps/details?id=net.routix.mqttdash)
- **跨平台 web**：[MQTTX](https://mqttx.app/)

这些 App 都支持：订阅 topic（接收狗的消息）、发布 topic（按钮、文本框、滑块）、显示历史。语音是二进制数据，普通 MQTT App **不能直接当成喇叭播放**——语音对讲那一步需要简单写个小 App 或网页（见"语音"章节）。

### Topic 设计草案

```
pet/<pet-id>/state          # 狗 → 手机：当前情绪状态 (sleep/idle/happy/...)
pet/<pet-id>/msg/from-pet   # 狗 → 手机：狗想说的话（短文本）
pet/<pet-id>/msg/to-pet     # 手机 → 狗：要在屏幕上显示的文本
pet/<pet-id>/cmd            # 手机 → 狗：指令（pat/feed/sleep/celebrate）
pet/<pet-id>/audio/from-pet # 狗 → 手机：PCM 流（二进制，chunks）
pet/<pet-id>/audio/to-pet   # 手机 → 狗：PCM 流
pet/<pet-id>/status         # 狗 → 手机：电池/温度/Wi-Fi RSSI/心跳 JSON
```

留 `<pet-id>` 是为了未来不止一只狗时不冲突。

### ESP32 端代码骨架

```cpp
#include <M5Unified.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>

WiFiClientSecure net;
PubSubClient mqtt(net);

const char* WIFI_SSID = "...";
const char* WIFI_PASS = "...";
const char* MQTT_HOST = "xxx.s1.eu.hivemq.cloud";   // HiveMQ Cloud 给你的地址
const int   MQTT_PORT = 8883;                       // TLS
const char* MQTT_USER = "...";
const char* MQTT_PASS = "...";
const char* PET_ID    = "puppy01";

void onMessage(char* topic, byte* payload, unsigned int len) {
  // 按 topic 分发：cmd / msg / audio
  // 文本指令小，可直接 ArduinoJson 解
  // 音频包二进制，丢进播放队列
}

void mqttConnect() {
  while (!mqtt.connected()) {
    String cid = String("dog-") + WiFi.macAddress();
    if (mqtt.connect(cid.c_str(), MQTT_USER, MQTT_PASS)) {
      mqtt.subscribe((String("pet/") + PET_ID + "/cmd").c_str());
      mqtt.subscribe((String("pet/") + PET_ID + "/msg/to-pet").c_str());
      mqtt.subscribe((String("pet/") + PET_ID + "/audio/to-pet").c_str());
    } else {
      delay(2000);
    }
  }
}

void setup() {
  M5.begin(M5.config());
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  while (WiFi.status() != WL_CONNECTED) delay(200);

  net.setInsecure();                       // MVP 偷懒；上线前换 CA
  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setCallback(onMessage);
  mqtt.setBufferSize(2048);                // 音频块大于默认 256
}

void loop() {
  if (!mqtt.connected()) mqttConnect();
  mqtt.loop();
  M5.update();
}
```

参考官方 PubSubClient 风格 MQTT 示例：
<https://github.com/m5stack/M5StickC-Plus/blob/master/examples/Advanced/MQTT/MQTT.ino>

## 语音对讲（需要稍多工作量）

普通 MQTT App 不放音频，所以"听到狗叫"这一段你有三种选择：

### 方案 1：浏览器小页面（最快做完）

挂一个 HTML+JS 网页，用 [MQTT over WebSocket](https://www.emqx.com/en/blog/connect-to-mqtt-broker-with-websocket)（HiveMQ 等托管 broker 都支持 WSS）连 broker，订阅 `audio/from-pet`，把 PCM 帧丢进 Web Audio API 播。
反向用 `getUserMedia()` 录手机麦，重采样到 16kHz 16-bit，按块 publish 到 `audio/to-pet`。
**优点**：不写原生 App，手机浏览器打开链接就用。
**缺点**：后台/锁屏播放会被浏览器停。

### 方案 2：用 Flutter / React Native 写个简单 App

```
- mqtt_client (Dart) / mqtt-react-hooks
- 录音：flutter_sound / react-native-audio-record
- 播放：just_audio / react-native-sound
```

**优点**：用户体验好、可推送。**缺点**：你要维护一个 App。

### 方案 3：服务端中转 + 推送

写个云函数订阅 `audio/from-pet`，转成 m4a 发推送通知。**复杂度高，先跳过**。

## 方案 B：自建 HTTP/WebSocket 服务端（长远）

如果以后想加 LLM 对话（让狗用 AI 回话）、TTS 语音合成、历史记录等，迟早要写个服务端。技术选型：

- 服务端：Node.js / Python FastAPI / Go
- 通信：WebSocket（双向）+ HTTPS（控制面）
- LLM：Claude API（见 `claude-api` skill），Anthropic SDK 直接接
- TTS：OpenAI TTS / 阿里云 / 字节豆包都行，输出 WAV/PCM 直接喂给 `M5.Speaker.playRaw`

这一步等 MQTT MVP 跑通了再升级。

## 方案 C：BLE 直连手机（不推荐）

理论上 ESP32-S3 + BLE 5 可以直连手机，参考 [Anthropic 官方 Claude Desktop Buddy](https://github.com/anthropics/claude-desktop-buddy) 的 Nordic UART Service 协议（`references/claude-desktop-buddy/REFERENCE.md` 已下载到本地）。但：

- 必须自己写手机 App（iOS 还要走 Core Bluetooth），开发量比 MQTT 大很多。
- BLE 出门就断（没 WiFi 时本来就用不上 MQTT，但远程没意义）。
- 适合"狗在桌上 + Claude Desktop"的就近交互场景，不适合"女朋友远在他乡发消息"的场景。

**结论**：我们要的"远程"特性 BLE 不胜任，方案 A 才合适。

## 资料来源

- M5Stack MQTT 官方示例：<https://github.com/m5stack/M5StickC-Plus/blob/master/examples/Advanced/MQTT/MQTT.ino>
- M5Stack EzData2（M5 官方 IoT 数据平台，备选 broker）：<https://docs.m5stack.com/en/guide/ezdata/ezdata_v2_protocol>
- M5Stack UIFlow MQTT 教程：<https://docs.m5stack.com/en/uiflow/advanced/mqtt>
- HiveMQ Cloud：<https://www.hivemq.com/products/mqtt-cloud-broker/>
- EMQX MQTT over WebSocket：<https://www.emqx.com/en/blog/connect-to-mqtt-broker-with-websocket>
- Claude Desktop Buddy BLE 协议（已 clone）：本地 `references/claude-desktop-buddy/REFERENCE.md`
