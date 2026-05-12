# WuffPet Web 控制台

电子宠物狗的 PWA 控制台。零构建，原生 ES module。

## 文件结构

```
web/
├── index.html              # 入口
├── app.js                  # 主逻辑，UI 编排
├── mqtt-client.js          # MQTT (WSS) 封装：连接、订阅、状态广播
├── audio-engine.js         # Web Audio：录音 → 16k int16 PCM 分块；播放队列
├── style.css               # 深色主题样式
├── manifest.webmanifest    # PWA manifest
├── sw.js                   # Service worker（应用外壳缓存）
└── icons/                  # SVG 图标占位
```

## 本地测试

```bash
cd web
python3 -m http.server 8080
```

浏览器访问 `http://localhost:8080`。`localhost` 在浏览器里被认为是 secure context，所以麦克风和 service worker 可用。

## 部署

任何静态托管都行：

- **GitHub Pages**：把 `web/` 推到 `gh-pages` 分支，或仓库根放一个 `index.html`，或者用 `/web` 子路径配置。
- **Cloudflare Pages / Vercel / Netlify**：直接把 `web/` 设为输出目录。
- 必须 HTTPS。

## 配置

首次打开会进入配置页。填：

| 字段 | 说明 |
|---|---|
| Broker URL | `wss://your-cluster.s1.eu.hivemq.cloud:8884/mqtt`（HiveMQ Cloud 的 WSS 端口） |
| 用户名/密码 | HiveMQ Cloud 的访问凭证 |
| Pet ID | 与 ESP32 固件里的 `PET_ID` 完全一致，例如 `puppy01` |

配置存在浏览器 `localStorage`。右上角齿轮按钮可以修改。

## MQTT Topic 契约（与固件保持一致）

| Topic | 方向 | Payload |
|---|---|---|
| `pet/<id>/state` | dog → web | JSON: `{ "state": "idle|sleep|attention|celebrate|heart|dizzy|busy" }` |
| `pet/<id>/status` | dog → web | JSON: `{ "battery": 87, "rssi": -42, "ts": 1789012345, "state": "idle" }` 周期发送充当心跳 |
| `pet/<id>/msg/from-pet` | dog → web | JSON `{ "text": "...", "ts": ... }` 或纯文本 |
| `pet/<id>/msg/to-pet` | web → dog | JSON `{ "text": "...", "ts": ... }`，retain=true |
| `pet/<id>/cmd` | web → dog | JSON `{ "cmd": "celebrate|heart|play|sleep", "ttl": 5000 }` |
| `pet/<id>/audio/from-pet` | dog → web | binary: WUFF header + int16 PCM |
| `pet/<id>/audio/to-pet` | web → dog | binary: WUFF header + int16 PCM |

### WUFF 二进制帧

```
offset 0..3   magic 'W' 'U' 'F' 'F'
offset 4..5   sample_rate uint16 LE   (16000)
offset 6      channels uint8           (1)
offset 7      bits uint8               (16)
offset 8..    int16 LE PCM samples
```

每帧 payload 部分 1024 samples = 2048 bytes。一帧 ≈ 64 ms。
连续发送，串接成流。

## 在线判定

如果 30 秒内没收到 `status`，认为狗狗离线：

- 显示离线 banner。
- 禁用语音 PTT 按钮和指令按钮。
- 文字消息仍可发（`retain=true`，broker 会保留给下次上线的设备）。

## iOS / Safari 注意

1. **HTTPS 必须**。`getUserMedia` 和 service worker 在 iOS Safari 只有 https/localhost 才工作。
2. **首次必须用户手势**。打开页面后第一次点击屏幕会自动 `AudioContext.resume()`。如果还没点过就按 PTT，PTT 按下事件本身也会 unlock。
3. **AudioContext sampleRate 不可控**。iOS 强制 48000，我们在 JS 里自己 downsample 到 16000，所以不依赖硬件。
4. **AudioWorklet 兼容**。Safari 14.5+ 支持 AudioWorklet，更老的版本会 fallback 到 ScriptProcessorNode（已废弃但还能用）。
5. **添加到主屏幕之后**没有地址栏，配置页和返回都在页面内。
6. **后台被冻结**。iOS 切到后台或锁屏，Web Audio 和 WebSocket 都会被暂停，收不到对讲音频。这是 PWA 的固有限制，需要原生 App 才能后台播放。
7. **录音音量经过 AGC**。我们启用了 `autoGainControl`、`noiseSuppression`、`echoCancellation`，对讲场景一般合适；如果固件端听起来太"压"，可以在 `audio-engine.js` 的 `getUserMedia` 里关掉。

## 调试 tips

- Chrome / Edge 开 DevTools → Application → Service Workers 可以强制刷新。
- 模拟离线：在 Network 面板选 Offline。
- MQTT 不通时打开 Console，看 `[mqtt] error` 行能看到原因（鉴权失败、CORS、证书等）。
- 测试 broker：[HiveMQ Cloud Free](https://www.hivemq.com/mqtt-cloud-broker/) 注册一个 cluster，WSS 端口 8884，路径 `/mqtt`。

## 不需要构建

所有依赖：

- `mqtt.min.js`：通过 `<script src="https://unpkg.com/mqtt/dist/mqtt.min.js">` 加载（CDN）。
  - 离线时 service worker 不会缓存跨域脚本，所以无网络时 MQTT 用不了——但应用外壳能打开。
  - 如果想完全离线可用，把 `mqtt.min.js` 下载到 `web/vendor/` 并改成 `<script src="vendor/mqtt.min.js">`。
- Web Audio API、MediaDevices、Service Worker：浏览器原生。
