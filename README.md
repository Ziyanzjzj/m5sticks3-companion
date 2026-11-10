# 电子宠物狗（M5StickS3）项目资料库

> 给女朋友的礼物：一只可以放在桌上的电子宠物狗，会有表情、可以接收远端手机消息，可以收/发语音。

## 硬件确认

你说的"mk5 sticks3"实际型号是 **M5StickS3**（M5Stack 在 2026 年 1 月发布的 ESP32-S3 版本，是 M5StickC PLUS2 的继任者，PLUS2 已 EOL）。
**注意**：市面上没有"M5StickC PLUS3"型号；最容易混淆的是旧款 M5StickC PLUS / PLUS2，硬件差异较大（PLUS 没有真正的扬声器，只有 buzzer；StickS3 才有 ES8311 codec + AW8737 功放 + MEMS 麦克风，能做真正的"语音"功能）。

巧合的是，M5StickS3 在 M5Stack 官方店里的副标题是 "Claude Desktop Buddy"——Anthropic 官方就用这个型号做了一个开源的桌面"电子宠物"参考实现（七种情绪状态、ASCII/GIF 角色、IMU 摇晃感应、按键交互）。我们的项目可以直接基于它改造。

## 目录结构

```
.
├── README.md                       # 本文件
├── docs/                           # 调研整理的开发资料
│   ├── 01-hardware-m5sticks3.md    # 硬件规格、引脚、外设
│   ├── 02-dev-setup.md             # 开发环境：Arduino / PlatformIO / ESP-IDF / UIFlow2
│   ├── 03-audio.md                 # 麦克风录音 + 扬声器播放（语音功能核心）
│   ├── 04-remote-comm.md           # WiFi / MQTT / BLE / HTTP / WebSocket 通信方案
│   ├── 05-reference-projects.md    # Claude Desktop Buddy / 小智 AI / Tamagotchi 等参考项目
│   └── 06-pet-dog-design.md        # 我们的电子宠物狗功能设计草案
└── references/                     # 已 clone 的参考代码仓库
    └── claude-desktop-buddy/       # Anthropic 官方 BLE 电子宠物固件（PlatformIO/Arduino）
```

## 下一步

1. 通读 `docs/06-pet-dog-design.md`，确认 MVP 功能范围（哪些先做、哪些以后做）。
2. 装好 `docs/02-dev-setup.md` 的开发环境，先把官方 M5Unified 的 Microphone/Speaker 示例烧上去跑通，确认硬件工作。
3. 按 `docs/04-remote-comm.md` 选定通信方案（MQTT 是性价比最高的入门选择）。
4. 从 `references/claude-desktop-buddy` 的状态机 + 表情系统改造起步，把通信层从 BLE-to-Mac 改成 MQTT/HTTP-to-Phone，并新增一个"狗"角色。

## 异地陪伴版固件（v2）

契约与固件实现说明（按键速查、测试方法）见 `docs/07-companion-protocol.md` §10。
快速测试：`test/host/run.sh`（主机单测）；`cd tools/device-probe && npm install --no-bin-links && node probe.js`（真机端到端）。
