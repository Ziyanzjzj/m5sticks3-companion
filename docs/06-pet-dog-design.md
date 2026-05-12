# 电子宠物狗 功能设计草案

> 这是一个**初稿**，主要用来对齐范围。开发前再过一遍砍掉/加上想要的功能。

## 一句话愿景

一只放在女朋友桌上的 4.8 × 2.4 cm 电子宠物狗，平时有自己的小情绪，可以收到你从远方发来的消息和语音，也可以"汪"一声让你知道她在想你。

## MVP（先做这些 → 能送出去）

| 功能 | 实现要点 | 优先级 |
|---|---|---|
| 表情系统：7 种情绪状态 | 复用 Claude Desktop Buddy 框架，新增 dog buddy | P0 |
| 默认动画：发呆 + 偶尔晃尾巴 + 眨眼 | `idle_0..idle_n` 多帧轮播 | P0 |
| 摇晃 → 头晕 dizzy 表情 | IMU 阈值检测，复用官方实现 | P0 |
| 倒扣 → 睡觉，补能量 | 加速度 z 轴向下 + 计时 | P0 |
| 远程发文字消息：手机 → 狗屏幕弹出 | MQTT topic `msg/to-pet`，文本滚动显示 | P0 |
| 远程发指令：手机 → 狗做表情 | MQTT topic `cmd`：pet/feed/play/sleep/celebrate | P0 |
| 狗发心跳/状态给手机 | MQTT topic `status`：电量、Wi-Fi 强度、上线时间、当前情绪 | P0 |
| 按 A 键 → 录一段语音，自动发给手机 | `audio/from-pet` 流式上传 PCM | P1 |
| 手机 → 狗发语音并播放 | `audio/to-pet`；MVP 用浏览器小页面发 | P1 |
| WiFi 配网：长按 A 进菜单选 SmartConfig | M5Unified 自带 SmartConfig | P0 |

**P0 估算 1~2 个周末，P1 再加一个周末**。

## V2（送出去后慢慢加）

- 心情值/饥饿值/亲密度：Tamagotchi 玩法。低亲密度 → sleep 多；高亲密度 → idle 时心心眼。每天衰减。
- 触摸感应：用 ESP32 内置 touch pad 接两根铜线当狗头/狗尾，"摸头"加亲密度（StickS3 GPIO 是否暴露需查 Hat 接口）。
- 红外:摇尾巴关电视（IR 发射）；看电视触发反应（IR 接收）。注意"IR 接收时必须关功放"。
- LLM 接入：狗收到消息后用 Claude API 想一句"狗回复"再给你（短句+表情）。需要写服务端（见 `claude-api` skill）。
- 定时提醒：手机端能设置"每天 22 点让狗提醒她睡觉"。
- 多人模式：你和她各一只狗，互相"汪"。

## 状态机草案（基于官方 Buddy 改）

```
                   ┌─────────────┐
                   │   sleep     │ ← 倒扣 / 30s 无交互
                   └──────┬──────┘
       任意按键 / 任意 MQTT 入站
                          ↓
                   ┌─────────────┐
              ┌───►│    idle     │◄──┐
              │    └──┬───┬───┬──┘   │
   消息已读  │       │   │   │      │ 表情指令结束
              │  收到 │   │  收到   │
              │ 消息  │   │ cmd     │
              │      ↓   ↓   ↓      │
              │  ┌─────────────┐    │
              └──│  attention  │    │
                 │  (含弹消息)  │    │
                 └──┬──────────┘    │
                    ↓               │
                 ┌─────────────┐    │
                 │  celebrate  │────┘
                 │   /heart    │
                 │   /dizzy    │
                 └─────────────┘
```

**情绪 → 动画映射**：

| State | 触发 | 视觉 | 声音 |
|---|---|---|---|
| sleep | 无交互 30s / 倒扣 | 闭眼，呼吸气泡 | 偶尔轻鼾声 |
| idle | 默认 | 眨眼 + 摇尾 + 四处看 | 静音 |
| attention | 来新消息 | 抬头，耳朵竖起，LED 闪 | "汪!" |
| celebrate | 收到 happy 指令 | 转圈 + 撒花 | 兴奋叫 |
| heart | 收到 love 指令 | 眼睛变心心 + 飘心 | 哼哼 |
| dizzy | 摇晃 | 转圈眼，晃 | 呜呜 |
| busy | 录音/上传中 | 嘴在动 / 进度条 | 静音 |

## 通信契约（MQTT topic 与 JSON）

`pet/puppy01/cmd`  ← 手机 publish：
```json
{ "cmd": "celebrate", "ttl": 5 }       // 庆祝 5 秒
{ "cmd": "heart" }
{ "cmd": "say", "text": "想你了" }      // 屏幕滚动显示
{ "cmd": "speak", "text": "晚安" }      // 触发 TTS（V2 服务端做）
```

`pet/puppy01/state`  → 手机 subscribe：
```json
{ "state": "idle", "battery": 87, "rssi": -42, "ts": 1789012345 }
{ "state": "attention", "msg_id": "m_001" }
```

`pet/puppy01/audio/from-pet`  → 手机 subscribe（二进制 chunk）：
```
header (8 bytes): magic 'WUFF' + sample_rate (u16) + channels (u8) + bits (u8)
payload: int16_t PCM 帧，每 chunk 1024 samples ≈ 64ms @ 16kHz
end: 一个 0-length chunk 或专门的 sentinel topic
```

（用 JSON 包二进制要 base64，效率差；MQTT 直接发 binary 更好。）

## 角色美术资源准备

最少要做的：
1. 一组 ASCII 狗，7 个表情 → 写 `src/buddies/dog.cpp`，每函数 < 30 行。
2. **或者**一组 GIF 狗，每帧 96px 宽，按官方 manifest 打包。

第二条更省工：网上找一组像素狗动画 → `tools/prep_character.py`（官方仓库自带）批量缩放到 96px → 拖到 Hardware Buddy 窗口推送，或 `tools/flash_character.py` 直接 USB 烧到 littlefs。

## 已知风险与坑

- **电量**：连续录音 + WiFi 发包很耗电。250 mAh 大概撑 2~3 小时连续工作，要靠"长时间 sleep + 周期性 idle"做电源管理。可考虑：30s 无交互 → 屏关 + WiFi 降频；放充电底座（磁吸）常驻。
- **音量与重启**：电池模式 `setVolume <= 191`，否则会重启（官方反复强调）。
- **Mic 与 Speaker 互斥**：录音和播放不能同时，对讲是"半双工"。
- **WiFi 配网体验**：第一次给女朋友她肯定不会配网，需要做 SoftAP 配网页面或者直接预置好 SSID。
- **隐私**：MQTT 传的语音是明文（即使 TLS，broker 端能解）。MVP 用 HiveMQ Free 没问题，长期建议自建。

## 开发顺序建议

1. **Day 1**：装环境，跑通 `docs/02-dev-setup.md` 的 Hello World。
2. **Day 2**：跑通 M5Unified Microphone/Speaker 示例 → 确认录音回放工作。
3. **Day 3**：在 HiveMQ Cloud 注册一个免费 broker，写最小 MQTT 收发例程，手机用 IoT MQTT Panel 测通。
4. **Day 4**：clone 出来的 `claude-desktop-buddy` 改造起步：替换板库为 M5Unified、把 BLE 桥换成 MQTT 桥、跑通 attention 状态。
5. **Day 5**：写 `dog.cpp` 或做 GIF 包，看到一只狗出现在屏幕上。
6. **Day 6~7**：加流式音频，完成 P0 全部功能。
7. **Day 8+**：装电池底座、3D 打印 / 买现成狗壳、配网体验打磨。

## 待你做的决定

1. **角色风格**：ASCII 极简 / GIF 像素艺术 / GIF 写实卡通？
2. **手机端**：第一版用现成 MQTT App 行不行？还是直接做个小网页给她收藏到桌面？
3. **是否要语音对讲**：MVP 阶段保留还是先省掉？
4. **要不要联网 LLM**："狗会自动回话"是惊喜还是反而怪？
5. **配网方式**：你这边帮她预先配好 WiFi，还是做 SmartConfig 让她带回家也能换 WiFi？
