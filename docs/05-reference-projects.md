# 参考项目（按相关度排序）

## ⭐ 1. Claude Desktop Buddy（Anthropic 官方）

**地址**：<https://github.com/anthropics/claude-desktop-buddy>
**已 clone**：`references/claude-desktop-buddy/`

Anthropic 官方为 M5StickC Plus 写的 BLE 电子宠物固件。即便你买的是 StickS3，它的**架构、状态机、ASCII 角色系统、GIF 动画引擎、IMU 手势识别、按键交互**几乎可以原样照抄，只要把：

- 板级库 `m5stack/M5StickCPlus` → 换成 `m5stack/M5Unified`
- BLE 通信层（Nordic UART → Claude Desktop） → 换成 MQTT → 手机

就能复用。

### 这个项目已经实现好的（直接拿来用）

- **七种情绪状态**：`sleep` / `idle` / `busy` / `attention` / `celebrate` / `dizzy` / `heart`，每种都有 ASCII 动画。
- **18 个角色**：axolotl、blob、cactus、capybara、cat、chonk、dragon、duck、ghost、goose、mushroom、octopus、owl、penguin、rabbit、robot、snail、turtle。**没有 dog**，做"狗"要新增一个 `src/buddies/dog.cpp`。
- **GIF 角色包**（96px 宽，每个 state 一/多个 GIF）：`characters/bufo/` 是完整示例。
- **IMU 手势**：摇晃 → dizzy；倒扣 → 睡觉补能量；用力摇 → 醒。`src/main.cpp` 里有完整状态机。
- **NVS 持久化**：宠物选择、统计数据、配置都存 ESP32 NVS，断电不丢。
- **按键 UI**：A=approve/next，B=deny/scroll，长按 A 进菜单。
- **Token-based "升级"动画**：每 50K 触发 celebrate（我们的版本可以换成"每聊 N 次升级"）。
- **HTML 操作手册**：`references/claude-desktop-buddy/docs/manual.html`

### 关键文件导览

```
src/main.cpp        — 主循环 + 状态机 + UI 屏（约 N 屏切换）
src/buddy.cpp       — 角色调度，根据当前选择派发到具体 buddy
src/buddies/*.cpp   — 每个角色一个文件，提供 7 个动画函数
src/character.cpp   — GIF 解码与渲染
src/ble_bridge.cpp  — 我们要替换的部分：BLE → MQTT
src/data.h          — Claude 来的 wire 协议解析（heartbeat/turn/permission）
src/xfer.h          — 文件推送接收（GIF 角色包从 PC 推到设备）
src/stats.h         — NVS 持久化
```

### 写"狗" buddy 的最小工作

参考 `src/buddies/cat.cpp` 复制改名为 `dog.cpp`，提供 7 个 ASCII 函数：

```cpp
void dog_sleep(int frame);
void dog_idle(int frame);
void dog_busy(int frame);
void dog_attention(int frame);
void dog_celebrate(int frame);
void dog_dizzy(int frame);
void dog_heart(int frame);
```

每个函数往屏幕画一帧 ASCII。ASCII 美术素材可以在 [ascii.co.uk](https://ascii.co.uk/art/dog) 之类站找，或者直接让我用代码生成。

或者更简单粗暴：**用 GIF 模式**。准备 7 张 96px 宽的 GIF（或一组 idle），按 manifest 格式打包，烧进 littlefs 就行，完全不用写 C++ 美术代码。

## ⭐ 2. 小智 AI（Xiaozhi）开源 ESP32 语音助手

**地址**：<https://github.com/78/xiaozhi-esp32>

中文开源的 ESP32-S3 AI 聊天机器人，已经支持 M5StickS3。**M5Stack 官方就有一篇教程教你用 M5Burner 把小智固件烧到 StickS3 当语音助手用**——这意味着：

- 麦克风采集 + ES8311 + 喇叭播放 + WiFi + WebSocket + 服务端 LLM 接入，**别人已经把整条链路调通了**。
- 它的服务端可以接 DeepSeek / Qwen / Claude 等大模型。
- 支持 MCP 协议远控（手机/PC 可发命令）。

**怎么用**：
- 想速成给女朋友"会说话的狗"——直接烧小智固件试一晚上。
- 想真正写自己的项目——读源码学 ES8311 + WebSocket + 流式音频实现。

相关介绍：
- <https://www.cnx-software.com/2026/01/23/m5stack-sticks3-esp32-s3-mini-iot-dev-kit-features-1-14-inch-color-display-speaker-and-mic-for-voice-interaction/>
- <https://dev.to/david_thomas/building-a-diy-esp32-s3-ai-voice-assistant-with-xiaozhi-mcp-2jjp>

## 3. ESP32 Tamagotchi 类项目

这些项目可以借鉴"成长系统 / 状态管理 / 饥饿值衰减"的设计思想（Anthropic 官方 Buddy 没做"饿了要喂"这种 Tamagotchi 经典玩法）：

- **EggSP32-Tama**（ST7789 240x240）：<https://github.com/luxk3/EggSP32-Tama>
- **ESP32-TamaPetchi**：<https://github.com/CyberXcyborg/ESP32-TamaPetchi>
- **anabolyc/Tamagotchi**（ESP8266/ESP32/Arduino）：<https://github.com/anabolyc/Tamagotchi>
- **TamaFi**（ESP32 + WiFi 互动）：<https://hackaday.io/project/201820-tamafi-reviving-the-classic-virtual-pet-with-a-te>
- **RBEGamer/TamagotchiESP32**：<https://github.com/RBEGamer/TamagotchiESP32>

## 4. M5Unified 官方示例

**地址**：<https://github.com/m5stack/M5Unified/tree/master/examples/Basic>

`examples/Basic/` 目录下的每个示例都是必读：

- `HowToUse` — 综合演示
- `Microphone` — 录音 + 波形显示 + 回放（`docs/03-audio.md` 引用了它）
- `Speaker` — 音调、WAV、多通道混音
- `Displays` — 文本、图形 API
- `Imu` — 加速度计 / 陀螺仪
- `Button` — A/B/Power 按键事件
- `Rtc` — 联网对时
- `Touch` — 触控（StickS3 不带屏幕触控，跳过）

## 5. 其他可能有用的库

- **ESP32-audioI2S**（MP3/AAC 解码）：<https://github.com/schreibfaul1/ESP32-audioI2S>。想播放 MP3 时用，但用 ES8311 codec 需要适配；M5Speaker 不带 MP3 解码。
- **TFT_eSPI**（高性能图形库）：<https://github.com/Bodmer/TFT_eSPI>。M5GFX 已经够用，进阶才碰它。
- **AsyncMqttClient**（非阻塞 MQTT）：<https://github.com/marvinroger/async-mqtt-client>。比 PubSubClient 更适合需要稳定吞吐的场景。
- **WebSocketsClient**（ESP32 WebSocket 客户端）：<https://github.com/Links2004/arduinoWebSockets>。走方案 B 时用。
