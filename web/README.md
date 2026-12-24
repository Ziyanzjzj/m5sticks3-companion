# 小分身 · 手机端 PWA

对象手里的 M5StickS3 上是「我」的像素分身；这个 PWA 是我这边的遥控器：
同步我的状态、收发文字/语音、看设备状态、互动记录和周报。

零构建，原生 ES module。唯一外部依赖是 CDN 上的 `mqtt@5.15.2`（版本已锁定）。
通信契约见 [`docs/07-companion-protocol.md`](../docs/07-companion-protocol.md)，本目录严格按它实现手机侧。

## 文件

```
web/
├── index.html          # 页面骨架：聊天 / 我的状态 / 设备 / 记录 四个 tab + 设置弹窗
├── app.js              # 主逻辑（连接、发件箱、聊天、语音拼装、状态同步、事件补拉、周报、想你）
├── protocol.js         # 纯函数：消息 ID、WUF2 编解码、12 种状态表、事件中文描述、合并、周报统计
├── mqtt-client.js      # mqtt.js 薄封装：订阅、QoS1 发布（等 PUBACK）
├── audio-engine.js     # 录音 → 8 kHz int16；int16 片段播放
├── db.js               # IndexedDB：聊天记录(含语音 PCM)、事件、待发队列
├── style.css           # 像素风暖色主题（取自分身调色板），自动深浅色
├── avatar/             # 由固件 avatar_frames.h 导出的 12 个分身动画精灵图
├── sw.js               # Service worker：外壳离线缓存
└── manifest.webmanifest
```

精灵图由 `python3 tools/e2e/gen-avatar-sprites.py` 从 `src/buddies/avatar_frames.h` 生成，固件换皮后重跑即可。

## 功能

| 页面 | 内容 |
|---|---|
| 聊天 | 文字气泡；🎤 切到「按住 说话」录音（≤20 s，<1 s 取消，上滑取消），以 8 kHz WUF2 分块发送；语音气泡点按播放；我发的消息显示 `发送中 → 已送达 → 已读/已听`；⏰ 定时发送（显示「定时 · 明早 08:00」）；她发来的文字在聊天页可见时自动回 `read`，语音播放时回 `played` |
| 我的状态 | 12 个状态按钮 + 自由模式，可选持续时长（默认/15 分…/手动结束），显示当前同步状态和剩余时间（读 retained `presence`，别的设备/快捷指令改的也能看到） |
| 设备 | 在线（`online` retained + 30 s 内有心跳）、电量（≤15% 高亮提醒）、信号、分身当前动画（真像素图）、饱食/心情/精力/亲密、未读数、最后互动时间；拍一拍 / 比心 / 庆祝 / 音量 / 折叠式远程 OTA 升级 |
| 记录 | 互动时间线（「21:03 她摸了摸你的头 ×3」，连续同类合并，含 `low_battery` 低电记录），通过 `log/req` 从上次 seq 补拉；周报：近 7 天按类型计数、每日条形图、一句话总结 |
| 想你 | 收到 `miss_you` 事件：顶部粉色横幅 + 震动（`navigator.vibrate`，iOS Safari 不支持震动），一键「我也想你」发 `miss_back` |

离线时（没连上 broker）文字、语音、回执、状态都进 IndexedDB 待发队列，刷新页面也不丢，连上后自动按顺序发出。
设备离线不影响发送：设备是持久会话，broker 会替它暂存 QoS1 消息。

## 本地运行

```bash
cd web && python3 -m http.server 8080
```

打开 `http://localhost:8080`（localhost 算安全上下文，麦克风和 service worker 可用）。
首次打开弹出设置：

| 字段 | 说明 |
|---|---|
| MQTT Broker | `wss://<cluster>.s1.eu.hivemq.cloud:8884/mqtt` |
| 用户名 / 密码 | HiveMQ Cloud 凭证 |
| PET_ID | 与固件 `PET_ID` 一致，如 `puppy01` |
| 怎么称呼对方 | 她 / 他 / TA，用于「她摸了摸你的头」这类文案 |

配置存 `localStorage`，聊天/事件存 IndexedDB（按 PET_ID 分库）。右上角 ⚙ 可修改。

## 部署

任意 HTTPS 静态托管：GitHub Pages、Cloudflare Pages、Netlify 等，把 `web/` 作为站点根目录。
iOS 用 Safari 打开 → 分享 → 「添加到主屏幕」。

## URL 快捷同步（iOS 快捷指令 / 安卓 Tasker）

打开下面的地址即自动连接、发布 retained `presence`，并显示「已同步 ✓」，之后自动清掉地址参数（刷新不会重复同步）：

| URL | 效果 |
|---|---|
| `https://你的域名/index.html?act=eat` | 我在吃饭，默认 60 分钟 |
| `?act=work&dur=0` | 我在上班，手动结束（`until=0`） |
| `?act=commute&dur=25` | 我在路上，25 分钟 |
| `?act=sleep` | 我睡啦，到次日 08:00 |
| `?act=music&label=在听周杰伦` | 自定义顶部文字（≤16 字） |
| `?act=free` | 回到自由模式 |

`act` 可选：`eat work code commute music rest sleep miss happy sad angry idle free`；`dur` 单位分钟，0 = 手动结束，不填 = 默认时长。

### iOS 快捷指令

1. 打开「快捷指令」→「自动化」→「+」→ 选触发条件，例如「到达」公司 /「连接 CarPlay」/「时间 12:00」/「打开 App：网易云音乐」。
2. 选「立即运行」（关闭「运行前询问」）。
3. 添加操作「打开 URL」，填 `https://你的域名/index.html?act=work&dur=0`。
4. 推荐先把 PWA 添加到主屏幕并打开过一次（保存好 broker 配置）。注意「打开 URL」会在 Safari 里打开，
   Safari 和主屏 PWA 的存储在 iOS 上是**分开的**，所以要在 Safari 里也完成一次设置。

常用组合：到公司 → `act=work&dur=0`；离开公司 → `act=commute`；到家 → `act=free`；睡眠专注模式开启 → `act=sleep`；打开音乐 App → `act=music`。

### 安卓 Tasker

1. 新建 Profile（如「位置」「时间」「App：网易云音乐」），Task 里加动作 **Net → Browse URL**，URL 填 `https://你的域名/index.html?act=music`。
2. 用 Chrome 打开时与已安装的 PWA 共享存储，配置一次即可。
3. 也可用 Automate / MacroDroid 的「打开网址」动作，效果相同。

## 测试

`tools/e2e/` 有完整端到端测试：本地 aedes broker（TCP + WebSocket）、静态服务器、按契约实现的模拟设备，
用系统 Chrome（puppeteer-core，headless + 假麦克风）驱动 PWA 跑全流程，并截图到 `tools/e2e/screenshots/`。

```bash
cd tools/e2e && npm install && npm test
```

## iOS / Safari 注意

- 必须 HTTPS；录音需用户手势（按住按钮本身就是），首次会弹麦克风权限。
- AudioContext 采样率不可控（常为 48 kHz），录音在 JS 里重采样到 8 kHz。
- PWA 切后台 / 锁屏后 WebSocket 会被挂起，回到前台自动重连并补拉事件（`log/req`），待发消息自动发出。
- `navigator.vibrate` 在 iOS 上不存在，「想你」只有横幅提示。
