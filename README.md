# 小分身 · M5StickS3 异地陪伴设备（v2.1）

> 给对象的桌面电子陪伴小人：基于 **M5StickS3**（ESP32-S3 + 1.14" 屏 + ES8311 麦克风/扬声器 + IMU），屏幕上是「我」的像素分身，通过 MQTT 与手机 PWA 双向互动。

## 核心能力

- **实时状态同步**：手机一键切换 12 种状态（吃饭 / 上班 / 写代码 / 路上 / 听歌 / 休息 / 睡觉 / 想你 / 开心 / 难过 / 生气 / 发呆）或自由模式，设备屏幕同步动画与顶部文字，并支持 iOS 快捷指令 / Android Tasker URL 自动同步。
- **双向文字与语音**：
  - 手机 → 设备：文字留言、8 kHz WUF2 语音消息（≤20 s）、定时送达（`show_at`）、送达/已读/已听回执。
  - 设备 → 手机：长按 A 录 16 kHz 语音发回、5 条快捷回复、双击 B 一键「想你」触发手机横幅与震动。
- **轻量养成与体感**：摸头、喂饭、零食、玩球、轻摇拍一拍、猛摇晕头、倒扣睡觉；本地 512 条事件环掉电保留并支持补拉，手机端自动汇总时间线与 7 天周报。
- **免重新烧录 WiFi 配网**：内置 SoftAP Captive Portal（热点 `Buddy-XXXX`），未配网开机自动开启，或随时在设备 **STATUS 页长按 B** 进入配网；最多保存 3 个 WiFi，支持不同地点自动切换。
- **远程维护与电源保护**：电量 ≤ 15% 自动提醒并上报 `low_battery` 事件；支持通过 MQTT `ota` 指令远程 HTTP(S) 升级固件（带电量保护与实时进度条）。

## 目录结构

```text
.
├── docs/
│   ├── 01-hardware-m5sticks3.md   # 硬件规格与引脚
│   ├── 02-dev-setup.md            # PlatformIO / Arduino 环境搭建
│   ├── 03-audio.md                # ES8311 半双工录音与播放设计
│   ├── 04-remote-comm.md          # WiFi / MQTT TLS 通信方案
│   ├── 05-reference-projects.md   # 参考项目
│   ├── 06-pet-dog-design.md       # 早期功能设计草案
│   └── 07-companion-protocol.md   # 固件 ↔ PWA 唯一通信与交互契约（v2）
├── src/                           # M5StickS3 固件（PlatformIO / Arduino）
│   ├── core.{h,cpp}               # 纯逻辑（WUF2、事件环、属性、按键/体感/低电，主机可测）
│   ├── net.{h,cpp} + portal.cpp   # NVS 多 WiFi、MQTT TLS、NTP、SoftAP 配网、串口桥
│   ├── ota.cpp                    # HTTP(S) 远程 OTA 升级
│   ├── store.cpp                  # LittleFS 持久化（消息、900KB 语音淘汰、事件环、属性）
│   ├── inbox.cpp / pet.cpp / ui.cpp / audio.cpp
│   └── buddies/avatar.{cpp,frames.h}
├── web/                           # 手机端 PWA（零构建 ES module，详见 web/README.md）
├── test/host/                     # 固件核心逻辑主机单测（g++ + ASan/UBSan）
├── tools/
│   ├── device-probe/              # 串口桥 + 真机端到端探针
│   ├── e2e/                       # PWA 单测、模拟设备 E2E、真机×真 PWA 联调
│   └── avatar/                    # 像素精灵切片与导出脚本
└── .github/workflows/deploy-pwa.yml  # GitHub Pages 自动部署 web/
```

## 快速上手（部署给对象用）

### 1. 准备 MQTT Broker（HiveMQ Cloud Free）
1. 注册 [HiveMQ Cloud](https://www.hivemq.com/mqtt-cloud-broker/) 免费集群，创建一个访问凭证（用户名 + 密码）。
2. 记下两套地址：
   - 固件 TLS：`xxx.s1.eu.hivemq.cloud`，端口 `8883`
   - 手机 PWA WSS：`wss://xxx.s1.eu.hivemq.cloud:8884/mqtt`

### 2. 配置并烧录固件
```bash
cp src/secrets.example.h src/secrets.h
# 编辑 src/secrets.h 填入 MQTT_HOST / MQTT_USER / MQTT_PASS / PET_ID（WIFI_SSID 可填可不填）
pio run -e m5stick-s3 -t upload
```
> 烧录提示：M5StickS3 使用 ESP32-S3 USB-CDC，烧录前需 **按住正面 A 键并轻按一下 PWR 键** 进入下载模式。

### 3. 给设备配 WiFi（无需重新烧录）
- 如果 `secrets.h` 未填 WiFi，开机后设备会自动开启热点 **`Buddy-XXXX`**（无密码）。
- 或随时在设备上按 B 切到 **状态页（STATUS）→ 长按 B → 选择「WiFi 配网」**。
- 手机连上 `Buddy-XXXX`，自动弹出配网页（或浏览器打开 `http://192.168.4.1`），选择 WiFi 并输入密码保存即可（最多记忆 3 个常用 WiFi）。

### 4. 部署手机 PWA
- 仓库已内置 [.github/workflows/deploy-pwa.yml](.github/workflows/deploy-pwa.yml)：在 GitHub 仓库 Settings → Pages 中选择 **GitHub Actions**，推送到 `main` 后自动部署 `web/` 到 HTTPS。
- 也可以把 `web/` 直接拖到 Cloudflare Pages / Netlify。
- 首次打开填好 Broker 信息后，可在设置弹窗点击 **「复制配置链接」**，快速把配置同步到 iOS Safari 与主屏 PWA（配置通过 `#hash` 传递，不经过服务器）。

## 按键速查

| 页面 | A 单击 | A 长按 | B 单击 | B 双击 | B 长按 |
|---|---|---|---|---|---|
| 宠物页 | 看未读 / 摸头 | 录音，松手发 | 消息列表 | 想你 | 互动菜单 |
| 消息详情 | 文字：下一条未读 / 语音：播停 | 录音回复 | 更早一条 | 回宠物页 | 快捷回复 |
| 消息列表 | 打开 | 录音 | 下移（到底→状态页） | 回宠物页 | — |
| 状态页 | — | 录音 | 回宠物页 | 回宠物页 | 系统菜单（配网/重启） |
| 菜单 | 确认 | — | 下移 | 关闭 | — |

## 测试

```bash
# 1. 固件纯逻辑主机单测（ASan + UBSan）
bash test/host/run.sh

# 2. PWA 协议单测 + 模拟设备 Puppeteer 全流程 E2E
cd tools/e2e && npm test

# 3. 真机串口桥端到端（需先刷 pio run -e bridge -t upload）
cd tools/device-probe && node probe.js --bridge --local
cd tools/e2e && npm run test:device
```
