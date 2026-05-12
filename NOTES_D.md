# Agent D 笔记：Web PWA + 双向语音对讲

## 完成清单

- [x] 配置页（broker / 用户名 / 密码 / Pet ID）持久化到 localStorage
- [x] 主页状态条：连接状态、电池、信号强度、最近心跳
- [x] 狗情绪 emoji + 中文 label
- [x] 文字消息发送（`msg/to-pet`，retain=true）
- [x] 四个快速指令按钮（celebrate / heart / play / sleep）
- [x] 收到的文字消息历史最近 10 条（含时间戳）
- [x] **语音对讲核心**：
  - PTT 按钮（按住录音 / 松开停止）
  - getUserMedia → AudioWorklet (fallback ScriptProcessor) → 线性插值 downsample 到 16 kHz → 1024 samples/chunk → WUFF 8字节 header → MQTT binary publish
  - 收 `audio/from-pet` → 解 header → AudioBufferSourceNode 串接队列播放
  - 录音电平条 + 播放电平条
- [x] 离线判定：30 秒无 `status` 视为离线，禁用语音和指令按钮
- [x] PWA：manifest + service worker（应用外壳缓存）+ 三个 SVG 图标
- [x] README.md 部署文档 + iOS 注意事项

## 已知限制

### iOS Safari
- **后台播放不可能**：切后台 / 锁屏后 AudioContext 和 WebSocket 都会被冻结。"狗叫了女朋友手机响一下"这种场景必须做原生 App 或服务端推送。
- **AudioWorklet** 在 Safari 14.5+ 才稳定。低于这个版本走 ScriptProcessor fallback，CPU 占用稍高。
- **AudioContext 必须用户手势激活**：我们在 document 上挂了 touchstart/click 监听，第一次点屏幕会 resume。如果用户没点就按 PTT，PTT 自己也会 unlock。
- **AudioContext sampleRate 不可控**：iOS 强制 48000，所以我们在 JS 里始终自己 downsample。

### MQTT
- `mqtt.js` 从 unpkg CDN 加载。离线时（service worker 装好后）应用外壳能打开，但 mqtt.js 拉不到，无法连 broker。
  - 若需完全离线，把 mqtt.min.js 下载到 `web/vendor/`，改 `index.html` 的 script src，并把它加进 `sw.js` 的 SHELL 列表。
- 默认 QoS 0。语音 chunk 用 QoS 0 是有意为之（丢一两个 64ms 没关系）。
- 文字消息 `msg/to-pet` 用 retain=true，所以离线后再上线的狗能补到最后一条。指令 `cmd` 不用 retain（避免重启时误触发庆祝）。

### 音频
- Downsample 用的是简单线性插值。对人声足够。如果将来要做 noise gate 或 VAD 自动收尾，可以在 audio-engine.js 里加。
- 播放队列直接 `_nextStartTime += duration`，如果丢包/延迟突然变大可能出现噪声衔接。简单策略：当 `_nextStartTime < currentTime + 0.02` 时重新对齐到 `now+0.02`（已实现）。
- 没有 echo cancellation 的固件端回声会被手机 AEC 抑制。MEMS mic + 喇叭很近可能有啸叫，对讲一律半双工（PTT 按下时，狗端最好不要同时播放）。
- 没有压缩（直接 16 kHz int16 PCM）。一帧 1024 samples ≈ 2 KB payload + 8 字节 header。32 KB/s 单向，WiFi 完全够。

## TODO（V2 想法，没做）

- 音量手势调整（拖动滑块改远端音量）
- 录音波形可视化（不只是 peak meter）
- 多狗切换（现在只支持一个 petId）
- 自动重连提示更友好（现在重连状态用 `dot-connecting` 表示，但用户不知道在做啥）
- 后台推送：要么走原生 App + APNs，要么云服务订阅 `audio/from-pet` 转 push notification
- 文字消息也加发送方历史（现在只显示狗→人）
- 安全：mqtt.js 走 wss 已加密到 broker，但 broker 端能解，敏感语音建议自建 broker
- i18n：当前界面文字硬编码中文

## 与固件的接口约定（请固件 agent 对齐）

订阅：
- 固件订阅 `pet/<id>/cmd`：JSON `{cmd, ttl}`，把 emoji 状态切到对应表情
- 固件订阅 `pet/<id>/msg/to-pet`：JSON `{text, ts}` 或纯文本 fallback
- 固件订阅 `pet/<id>/audio/to-pet`：binary，前 8 字节 WUFF header，后面 int16 LE PCM 16kHz mono

发布：
- 固件发布 `pet/<id>/status`：周期（建议 5~10s）发 `{battery, rssi, ts, state}`，**这个 topic 充当心跳，web 端 30s 收不到就判离线**
- 固件发布 `pet/<id>/state`：状态切换时发 `{state, msg_id?}`
- 固件发布 `pet/<id>/msg/from-pet`：狗想说话时发 `{text, ts}` 或纯文本
- 固件发布 `pet/<id>/audio/from-pet`：每 chunk 1024 samples，**必须加 8 字节 WUFF header**，否则 web 端按 raw PCM @ 16kHz 兜底解析（仍可用，但建议加上）

## 验收

- 文件语法肉眼审查 OK，无 console error 风险点
- 本地 `python3 -m http.server 8080` 可启动；浏览器访问能看到配置页 → 填假数据进主页 → MQTT 连不上会显示"连接出错"，UI 不崩
- 完整端到端要等固件 agent 完成后再联调
